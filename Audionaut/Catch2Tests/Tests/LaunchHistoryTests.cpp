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
            const auto info = recordLaunch(history, "1.11.0", start, false);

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
                const auto again = recordLaunch(history, "1.11.0", start + 3 * day + day / 2, false);

                THEN("the previous version is the running one and whole days are counted")
                {
                    REQUIRE(again.previousVersion == "1.11.0");
                    REQUIRE(again.launchCount == 2);
                    REQUIRE(again.daysSinceFirstLaunch == 3);
                }
            }

            AND_WHEN("a newer version launches")
            {
                const auto updated = recordLaunch(history, "1.12.0", start + 10 * day, false);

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
                const auto earlier = recordLaunch(history, "1.11.0", start - 5 * day, false);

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
            const auto info = recordLaunch(history, "1.11.0", start, true);

            THEN("the previous version is unknown rather than none")
            {
                REQUIRE(info.previousVersion == "unknown");
                REQUIRE(info.launchCount == 1);
            }

            AND_WHEN("it launches again")
            {
                const auto again = recordLaunch(history, "1.11.0", start + day, true);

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
