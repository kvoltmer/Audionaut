//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Interface/Models/PlayListRows.h"

#include "TestEngine.h"
#include "TestUtils.h"

using namespace audium;

// The play list table shows a row per clip and, between them, a row for
// every stretch of the timeline no clip covers. buildPlayListRows() is the
// one place that knows which row is which.
SCENARIO("the play list's rows are its clips and the gaps between them", "[interface][playlist][rows]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("a track with one clip at the start") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto first = playList->getPlayListItem(0);
        auto region = first->getRegion();
        const auto length = first->getAbsolutePositionRange(seconds).getLength();
        REQUIRE(length > 0.0);

        auto placeAt = [&] (double positionSeconds) {
            return playList->createPlayListItemAtPositionUI(region, positionSeconds, seconds);
        };

        THEN("a clip at the start is the only row") {
            const auto rows = buildPlayListRows(*playList);
            REQUIRE(rows == std::vector<PlayListRow>{ { 0, false } });
        }

        WHEN("a second clip follows back to back") {
            playList->createPlayListItemUI(region, PlayListPlace::afterItem, 0);

            THEN("there are two clip rows and no gap") {
                const auto rows = buildPlayListRows(*playList);
                REQUIRE(rows == std::vector<PlayListRow>{ { 0, false }, { 1, false } });
            }
        }

        WHEN("a second clip sits behind a gap") {
            placeAt(2.5 * length);

            THEN("the gap has a row in front of the clip behind it, with its length") {
                const auto rows = buildPlayListRows(*playList);
                REQUIRE(rows.size() == 3);
                REQUIRE(rows[0] == PlayListRow{ 0, false });
                REQUIRE(rows[1].isGap);
                REQUIRE(rows[1].itemIndex == 1);
                REQUIRE(playList->getGapsBefore(seconds)[static_cast<size_t>(rows[1].itemIndex)] == Catch::Approx(1.5 * length));
                REQUIRE(rows[2] == PlayListRow{ 1, false });

                AND_THEN("rows and clips map onto each other, a gap onto no clip") {
                    REQUIRE(rowForItem(rows, 0) == 0);
                    REQUIRE(rowForItem(rows, 1) == 2);
                    REQUIRE(rowForItem(rows, 2) == -1);
                    REQUIRE(itemForRow(rows, 0) == 0);
                    REQUIRE(itemForRow(rows, 1) == -1);
                    REQUIRE(itemForRow(rows, 2) == 1);
                    REQUIRE(itemForRow(rows, 3) == -1);
                    REQUIRE(itemForRow(rows, -1) == -1);
                }
            }
        }

        WHEN("the first clip does not start at the begin of the timeline") {
            first->setAbsolutePosition(0.5 * length, seconds);

            THEN("the time in front of it is a gap too") {
                const auto rows = buildPlayListRows(*playList);
                REQUIRE(rows.size() == 2);
                REQUIRE(rows[0].isGap);
                REQUIRE(rows[0].itemIndex == 0);
                REQUIRE(playList->getGapsBefore(seconds)[static_cast<size_t>(rows[0].itemIndex)] == Catch::Approx(0.5 * length));
                REQUIRE(rows[1] == PlayListRow{ 0, false });
            }
        }

        WHEN("clips overlap") {
            placeAt(0.75 * length);
            placeAt(1.5 * length);

            THEN("there is no gap") {
                const auto rows = buildPlayListRows(*playList);
                REQUIRE(rows.size() == 3);
                for (const auto& row : rows)
                    REQUIRE_FALSE(row.isGap);
            }
        }

        WHEN("a short clip lies inside a long one and a third follows the long one") {
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                     juce::Range<double>(0.0, 0.25 * length),
                                                     track,
                                                     region->getResourceGroup(),
                                                     region,
                                                     seconds);
            REQUIRE(shortRegion != nullptr);
            playList->createPlayListItemAtPositionUI(shortRegion, 0.25 * length, seconds);
            placeAt(length);
            REQUIRE(playList->getNumItems() == 3);

            THEN("the end of the short clip opens no gap: the long one still covers the timeline") {
                const auto rows = buildPlayListRows(*playList);
                REQUIRE(rows.size() == 3);
                for (const auto& row : rows)
                    REQUIRE_FALSE(row.isGap);
            }
        }

        WHEN("two clips miss each other by less than a millisecond") {
            placeAt(length + 0.0004);

            THEN("that is no gap worth a row") {
                REQUIRE(buildPlayListRows(*playList).size() == 2);
            }
        }

        WHEN("there are several gaps") {
            first->setAbsolutePosition(length, seconds);
            placeAt(3.0 * length);
            placeAt(4.0 * length);
            placeAt(6.0 * length);

            THEN("each one has its row and the clips keep their play list order") {
                const auto rows = buildPlayListRows(*playList);
                REQUIRE(rows.size() == 7);
                const std::vector<bool> gaps { true, false, true, false, false, true, false };
                const std::vector<int> items { 0, 0, 1, 1, 2, 3, 3 };
                for (size_t i = 0; i < rows.size(); ++i) {
                    REQUIRE(rows[i].isGap == gaps[i]);
                    REQUIRE(rows[i].itemIndex == items[i]);
                }
                REQUIRE(playList->getGapsBefore(seconds)[static_cast<size_t>(rows[0].itemIndex)] == Catch::Approx(length));
                REQUIRE(playList->getGapsBefore(seconds)[static_cast<size_t>(rows[2].itemIndex)] == Catch::Approx(length));
                REQUIRE(playList->getGapsBefore(seconds)[static_cast<size_t>(rows[5].itemIndex)] == Catch::Approx(length));
            }
        }
    }
}
