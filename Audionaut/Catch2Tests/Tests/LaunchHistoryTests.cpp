//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>

#include "Util/LaunchHistory.h"

using namespace audium;

namespace
{
    constexpr juce::int64 day = 24 * 60 * 60;
    constexpr juce::int64 start = 1'800'000'000;
}

SCENARIO("launches tell a new installation from an update and a return", "[util][launch]")
{
    GIVEN("an installation that never launched")
    {
        LaunchHistory history;

        WHEN("it launches for the first time")
        {
            const auto info = recordLaunch(history, "1.11.0", start, false, true);

            THEN("there is no previous version and the count starts at one")
            {
                REQUIRE(info.previousVersion == "none");
                REQUIRE(info.launchCount == 1);
                REQUIRE(info.daysSinceFirstLaunch == 0);
            }

            THEN("the history remembers the launch")
            {
                REQUIRE(history.lastVersion == "1.11.0");
                REQUIRE(history.launchCount == 1);
                REQUIRE(history.firstLaunchSeconds == start);
            }

            AND_WHEN("the same version launches again three and a half days later")
            {
                const auto again = recordLaunch(history, "1.11.0", start + 3 * day + day / 2, false, true);

                THEN("the previous version is the running one and whole days are counted")
                {
                    REQUIRE(again.previousVersion == "1.11.0");
                    REQUIRE(again.launchCount == 2);
                    REQUIRE(again.daysSinceFirstLaunch == 3);
                }
            }

            AND_WHEN("a newer version launches")
            {
                const auto updated = recordLaunch(history, "1.12.0", start + 10 * day, false, true);

                THEN("the previous version is the old one, the first launch stays")
                {
                    REQUIRE(updated.previousVersion == "1.11.0");
                    REQUIRE(updated.launchCount == 2);
                    REQUIRE(updated.daysSinceFirstLaunch == 10);
                    REQUIRE(history.lastVersion == "1.12.0");
                    REQUIRE(history.firstLaunchSeconds == start);
                }
            }

            AND_WHEN("the clock was set back before the next launch")
            {
                const auto earlier = recordLaunch(history, "1.11.0", start - 5 * day, false, true);

                THEN("no negative days are reported")
                {
                    REQUIRE(earlier.daysSinceFirstLaunch == 0);
                    REQUIRE(history.firstLaunchSeconds == start);
                }
            }
        }
    }

    GIVEN("an installation used before launches were recorded")
    {
        LaunchHistory history;

        WHEN("it launches")
        {
            const auto info = recordLaunch(history, "1.11.0", start, true, true);

            THEN("the previous version is unknown rather than none")
            {
                REQUIRE(info.previousVersion == "unknown");
                REQUIRE(info.launchCount == 1);
            }

            AND_WHEN("it launches again")
            {
                const auto again = recordLaunch(history, "1.11.0", start + day, true, true);

                THEN("the history answers from then on")
                {
                    REQUIRE(again.previousVersion == "1.11.0");
                    REQUIRE(again.launchCount == 2);
                    REQUIRE(again.daysSinceFirstLaunch == 1);
                }
            }
        }
    }
}

SCENARIO("launches made while the statistics question is open keep what the first one found", "[util][launch]")
{
    GIVEN("a new installation whose first launch ended before the question was answered")
    {
        LaunchHistory history;
        const auto first = recordLaunch(history, "1.11.0", start, false, false);

        THEN("the first launch found no previous version and keeps that")
        {
            REQUIRE(first.previousVersion == "none");
            REQUIRE(history.unreportedPreviousVersion == "none");
        }

        WHEN("the second launch is answered")
        {
            // by now the installation has left traces of an earlier run
            const auto second = recordLaunch(history, "1.11.0", start + day, true, false);

            THEN("it still reports a new installation, with its real count")
            {
                REQUIRE(second.previousVersion == "none");
                REQUIRE(second.launchCount == 2);
                REQUIRE(second.daysSinceFirstLaunch == 1);
            }
        }

        WHEN("the question was answered in the settings and the next launch is reportable")
        {
            const auto second = recordLaunch(history, "1.11.0", start + day, true, true);

            THEN("that launch reports the new installation and ends the waiting")
            {
                REQUIRE(second.previousVersion == "none");
                REQUIRE(history.unreportedPreviousVersion.isEmpty());
            }

            AND_WHEN("it launches once more")
            {
                const auto third = recordLaunch(history, "1.11.0", start + 2 * day, true, true);

                THEN("the previous version is the running one")
                {
                    REQUIRE(third.previousVersion == "1.11.0");
                    REQUIRE(third.launchCount == 3);
                }
            }
        }
    }

    GIVEN("an installation updated twice while the question stayed open")
    {
        LaunchHistory history;
        recordLaunch(history, "1.11.0", start, true, true);
        recordLaunch(history, "1.12.0", start + day, true, false);

        WHEN("a third version launches, still unanswered")
        {
            const auto info = recordLaunch(history, "1.13.0", start + 2 * day, true, false);

            THEN("the previous version is the one before the first unreported launch")
            {
                REQUIRE(info.previousVersion == "1.11.0");
                REQUIRE(history.lastVersion == "1.13.0");
            }
        }
    }

    GIVEN("an installation from before launches were recorded that never answered the question")
    {
        LaunchHistory history;

        WHEN("it launches the new version")
        {
            const auto info = recordLaunch(history, "1.11.0", start, true, false);

            THEN("it does not pass for a new installation")
            {
                REQUIRE(info.previousVersion == "unknown");
                REQUIRE(history.unreportedPreviousVersion == "unknown");
            }
        }
    }
}
