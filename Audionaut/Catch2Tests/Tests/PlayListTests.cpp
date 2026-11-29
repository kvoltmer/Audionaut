#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Region/AudioRegionContainer.h"

#include "TestEngine.h"
#include "TestUtils.h"

using namespace audium;

// The UI entry points of the play list: dropping a region onto the list
// (createPlayListItemUI), placing it at a timeline position
// (createPlayListItemAtPositionUI) and deleting a clip with or without its
// region.
SCENARIO("play list items are created from regions and keep their order", "[engine][playlist]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("a new project whose track holds one clip at the start") {
        // a fresh project imports into the temp directory rather than into
        // whatever project directory an earlier test left behind
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        REQUIRE(playList->getNumItems() == 1);
        auto first = playList->getPlayListItem(0);
        auto region = first->getRegion();
        const auto length = first->getDurationTime(clocks);
        REQUIRE(length > 0.0);
        REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));

        WHEN("a second item is created from the same region at the end of the list") {
            auto second = playList->createPlayListItemUI(region, playList->getNumItems());

            THEN("it follows the first clip back to back") {
                REQUIRE(second != nullptr);
                REQUIRE(playList->getNumItems() == 2);
                REQUIRE(playList->getPlayListItem(1) == second);
                REQUIRE(second->getRegion() == region);
                REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(playList->sortedByPosition());
                REQUIRE(playList->getTotalLength(clocks) == Catch::Approx(2.0 * length));
            }
        }

        WHEN("an item is inserted before the first clip") {
            auto inserted = playList->createPlayListItemUI(region, 0);

            THEN("it takes the start and pushes the existing clip out of its way") {
                REQUIRE(inserted != nullptr);
                REQUIRE(playList->getNumItems() == 2);
                REQUIRE(playList->getPlayListItem(0) == inserted);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("a long item is inserted in the middle of back to back clips") {
            // three short clips follow the first one back to back; the
            // region dropped in front of the second one is four times as
            // long as the clip it lands on
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            const auto shortLength = 0.25 * length;
            auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                     juce::Range<double>(0.0, shortLength),
                                                     track,
                                                     region->getResourceGroup(),
                                                     region,
                                                     clocks);
            REQUIRE(shortRegion != nullptr);

            std::vector<std::shared_ptr<PlayListItem>> before { first };
            for (int i = 0; i < 3; ++i)
                before.push_back(playList->createPlayListItemUI(shortRegion, playList->getNumItems()));
            REQUIRE(playList->getNumItems() == 4);
            REQUIRE(before[1]->getAbsolutePosition(clocks) == Catch::Approx(length));
            REQUIRE(before[2]->getAbsolutePosition(clocks) == Catch::Approx(length + shortLength));
            REQUIRE(before[3]->getAbsolutePosition(clocks) == Catch::Approx(length + 2.0 * shortLength));

            auto inserted = playList->createPlayListItemUI(region, 1);

            THEN("every clip from the insert point on moves right by its length") {
                REQUIRE(inserted != nullptr);
                REQUIRE(playList->getNumItems() == 5);
                REQUIRE(playList->getPlayListItem(0) == before[0]);
                REQUIRE(playList->getPlayListItem(1) == inserted);
                REQUIRE(playList->getPlayListItem(2) == before[1]);
                REQUIRE(playList->getPlayListItem(3) == before[2]);
                REQUIRE(playList->getPlayListItem(4) == before[3]);

                REQUIRE(before[0]->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(before[1]->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                REQUIRE(before[2]->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length + shortLength));
                REQUIRE(before[3]->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length + 2.0 * shortLength));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("an item is inserted in front of clips with gaps between them") {
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            const auto shortLength = 0.25 * length;
            auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                     juce::Range<double>(0.0, shortLength),
                                                     track,
                                                     region->getResourceGroup(),
                                                     region,
                                                     clocks);
            REQUIRE(shortRegion != nullptr);
            // behind the first clip: a short one back to back, a gap of half
            // a clip, two short ones back to back, a wide gap, a last one
            auto second = playList->createPlayListItemUI(shortRegion, 1);
            auto third = playList->createPlayListItemAtPositionUI(shortRegion, 1.75 * length, clocks);
            auto fourth = playList->createPlayListItemUI(shortRegion, 3);
            auto fifth = playList->createPlayListItemAtPositionUI(shortRegion, 5.0 * length, clocks);
            REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(length));
            REQUIRE(fourth->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
            REQUIRE(playList->getPlayListItem(4) == fifth);

            auto inserted = playList->createPlayListItemUI(region, 1);

            THEN("each gap takes up part of the shift until none is left") {
                REQUIRE(playList->getPlayListItem(1) == inserted);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                // displaced by the whole length
                REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                // the gap of half a clip is used up, half the shift remains
                REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.25 * length));
                REQUIRE(fourth->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));
                // the wide gap takes the rest
                REQUIRE(fifth->getAbsolutePosition(clocks) == Catch::Approx(5.0 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("an item is inserted in front of clips that overlap") {
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                     juce::Range<double>(0.0, 0.25 * length),
                                                     track,
                                                     region->getResourceGroup(),
                                                     region,
                                                     clocks);
            REQUIRE(shortRegion != nullptr);
            // each clip starts a quarter before the end of the one in front
            auto second = playList->createPlayListItemAtPositionUI(region, 0.75 * length, clocks);
            auto third = playList->createPlayListItemAtPositionUI(region, 1.5 * length, clocks);
            REQUIRE(playList->getPlayListItem(1) == second);
            REQUIRE(playList->getPlayListItem(2) == third);

            auto inserted = playList->createPlayListItemUI(shortRegion, 1);

            THEN("the clips behind it move as one and keep their overlap") {
                REQUIRE(playList->getPlayListItem(1) == inserted);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(0.75 * length));
                REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(1.75 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("an item is inserted between two clips with a gap between them") {
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            const auto shortLength = 0.25 * length;
            auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                     juce::Range<double>(0.0, shortLength),
                                                     track,
                                                     region->getResourceGroup(),
                                                     region,
                                                     clocks);
            REQUIRE(shortRegion != nullptr);
            // the first clip, a gap of half its length, then two clips back to back
            auto second = playList->createPlayListItemAtPositionUI(region, 1.5 * length, clocks);
            auto third = playList->createPlayListItemUI(region, 2);
            REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));

            AND_WHEN("it fits into the gap") {
                auto inserted = playList->createPlayListItemUI(shortRegion, 1);

                THEN("it follows the clip in front of it and nothing moves") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));
                }
            }

            AND_WHEN("it is longer than the gap") {
                auto inserted = playList->createPlayListItemUI(region, 1);

                THEN("it follows the clip in front of it and the clips behind move by what the gap lacks") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                    REQUIRE(playList->sortedByPosition());
                }
            }
        }

        WHEN("an item is inserted before a first clip that leaves room in front of it") {
            first->setAbsolutePosition(2.0 * length, clocks);
            auto second = playList->createPlayListItemUI(region, playList->getNumItems());
            REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));

            auto inserted = playList->createPlayListItemUI(region, 0);

            THEN("it takes the room and nothing moves") {
                REQUIRE(playList->getPlayListItem(0) == inserted);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
            }
        }

        WHEN("an item is inserted in the middle of a long play list") {
            // long enough for a sort to leave its small-range path: the
            // new clip starts where the one it displaces starts and has to
            // stay in front of it
            std::vector<std::shared_ptr<PlayListItem>> before { first };
            for (int i = 1; i < 64; ++i)
                before.push_back(playList->createPlayListItemUI(region, playList->getNumItems()));

            auto inserted = playList->createPlayListItemUI(region, 32);

            THEN("it sits at its index and every clip behind it moved by its length") {
                REQUIRE(playList->getNumItems() == 65);
                REQUIRE(playList->getPlayListItem(32) == inserted);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(32.0 * length));
                for (int i = 0; i < 64; ++i) {
                    REQUIRE(playList->getPlayListItem(i < 32 ? i : i + 1) == before[static_cast<size_t>(i)]);
                    REQUIRE(before[static_cast<size_t>(i)]->getAbsolutePosition(clocks)
                            == Catch::Approx((i < 32 ? i : i + 1) * length).margin(1.0e-9));
                }
            }
        }

        WHEN("an item is placed at a free position further down the timeline") {
            const auto position = 3.0 * length;
            auto placed = playList->createPlayListItemAtPositionUI(region, position, clocks);

            THEN("it sits at that position after the first clip, leaving the gap empty") {
                REQUIRE(placed != nullptr);
                REQUIRE(playList->getNumItems() == 2);
                REQUIRE(playList->getPlayListItem(1) == placed);
                REQUIRE(placed->getAbsolutePosition(clocks) == Catch::Approx(position));
                REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(playList->itemAtAbsolutePosition(position + 0.5 * length, clocks) == placed.get());
                REQUIRE(playList->itemAtAbsolutePosition(2.0 * length, clocks) == nullptr);
                REQUIRE(playList->getTotalLength(clocks) == Catch::Approx(position + length));
            }
        }

        WHEN("the clip is deleted but its region is kept") {
            playList->deletePlayListItem(0);

            THEN("the play list is empty and the region is still available") {
                REQUIRE(playList->getNumItems() == 0);
                REQUIRE_FALSE(playList->exitsInPlayList(region.get()));
                auto regions = region->getResourceGroup()->getAudioRegionContainer();
                REQUIRE(regions->getNumRegions() == 1);
                REQUIRE(regions->getRegion(0) == region);
            }
        }

        WHEN("the clip is deleted together with its region") {
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            // deleting the region already takes its clips with it, so the
            // return value (the final deleteObject finds nothing) says false
            // here although everything was removed - assert the effect
            playList->deletePlayListItem(first.get(), true);

            THEN("neither the clip nor the region is left") {
                REQUIRE(playList->getNumItems() == 0);
                REQUIRE(regions->getNumRegions() == 0);
            }
        }
    }
}

// Reordering a row of the play list (movePlayListItemBefore): the clip takes
// its new place and the clips it passes take up the room it left, so a
// play list without gaps stays without gaps.
SCENARIO("moving a play list item to another row leaves no gap", "[engine][playlist][move]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("clips A, B and C back to back, B shorter than the others") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto a = playList->getPlayListItem(0);
        auto region = a->getRegion();
        const auto length = a->getDurationTime(clocks);
        const auto shortLength = 0.25 * length;

        auto regions = region->getResourceGroup()->getAudioRegionContainer();
        auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                 juce::Range<double>(0.0, shortLength),
                                                 track,
                                                 region->getResourceGroup(),
                                                 region,
                                                 clocks);
        REQUIRE(shortRegion != nullptr);
        auto b = playList->createPlayListItemUI(shortRegion, 1);
        auto c = playList->createPlayListItemUI(region, 2);
        REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(length));
        REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(length + shortLength));
        const auto totalLength = playList->getTotalLength(clocks);

        auto requireOrder = [&] (std::vector<std::shared_ptr<PlayListItem>> order)
        {
            auto position = 0.0;
            for (size_t i = 0; i < order.size(); ++i) {
                REQUIRE(playList->getPlayListItem(static_cast<int>(i)) == order[i]);
                REQUIRE(order[i]->getAbsolutePosition(clocks) == Catch::Approx(position).margin(1.0e-9));
                position += order[i]->getDurationTime(clocks);
            }
            REQUIRE(playList->getTotalLength(clocks) == Catch::Approx(totalLength));
            REQUIRE(playList->sortedByPosition());
        };

        WHEN("C is moved before B") {
            playList->movePlayListItemBefore(2, 1);
            THEN("the order is A, C, B without a gap") { requireOrder({ a, c, b }); }
        }

        WHEN("C is moved before A") {
            playList->movePlayListItemBefore(2, 0);
            THEN("the order is C, A, B without a gap") { requireOrder({ c, a, b }); }
        }

        WHEN("B is moved before A") {
            playList->movePlayListItemBefore(1, 0);
            THEN("the order is B, A, C without a gap") { requireOrder({ b, a, c }); }
        }

        WHEN("A is moved before C") {
            playList->movePlayListItemBefore(0, 2);
            THEN("the order is B, A, C without a gap") { requireOrder({ b, a, c }); }
        }

        WHEN("A is moved to the end") {
            playList->movePlayListItemBefore(0, 3);
            THEN("the order is B, C, A without a gap") { requireOrder({ b, c, a }); }
        }

        WHEN("B is moved to the end") {
            playList->movePlayListItemBefore(1, 3);
            THEN("the order is A, C, B without a gap") { requireOrder({ a, c, b }); }
        }

        WHEN("a clip is moved to where it already is") {
            playList->movePlayListItemBefore(1, 1);
            playList->movePlayListItemBefore(1, 2);
            THEN("nothing changes") { requireOrder({ a, b, c }); }
        }

        WHEN("a fourth clip sits behind a gap and B is moved before A") {
            auto d = playList->createPlayListItemAtPositionUI(shortRegion, 4.0 * length, clocks);
            REQUIRE(playList->getPlayListItem(3) == d);
            playList->movePlayListItemBefore(1, 0);

            THEN("the clips in front of the gap swap and the clip behind it stays") {
                REQUIRE(playList->getPlayListItem(0) == b);
                REQUIRE(playList->getPlayListItem(1) == a);
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(shortLength));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(length + shortLength));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(4.0 * length));
            }
        }
    }
}

// Deleting a gap row of the play list (closeGapBefore): everything behind
// the gap moves left by its length, later gaps keep theirs.
SCENARIO("closing a gap moves the clips behind it left", "[engine][playlist][gap]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("clips A, B, C and D with a gap in front of A, of C and of D") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto a = playList->getPlayListItem(0);
        auto region = a->getRegion();
        const auto length = a->getDurationTime(clocks);

        a->setAbsolutePosition(0.5 * length, clocks);
        auto b = playList->createPlayListItemUI(region, 1);
        auto c = playList->createPlayListItemAtPositionUI(region, 4.5 * length, clocks);
        auto d = playList->createPlayListItemAtPositionUI(region, 7.0 * length, clocks);
        REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));

        WHEN("the gap in front of C is closed") {
            REQUIRE(playList->closeGapBefore(2));

            THEN("C follows B, D keeps its distance to C and the clips in front stay") {
                REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(0.5 * length));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(5.0 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("the gap in front of the first clip is closed") {
            REQUIRE(playList->closeGapBefore(0));

            THEN("everything moves to the begin of the timeline") {
                REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(4.0 * length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(6.5 * length));
            }
        }

        WHEN("there is no gap in front of the item, or no such item") {
            THEN("nothing moves") {
                REQUIRE_FALSE(playList->closeGapBefore(1));
                REQUIRE_FALSE(playList->closeGapBefore(4));
                REQUIRE_FALSE(playList->closeGapBefore(-1));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(7.0 * length));
            }
        }
    }
}

// A play list item whose region_id points at no region (hand-edited project,
// or left behind by an older bug) used to be kept with a null region and
// crashed later - in deinit(), the scheduler, export. It must be dropped on
// load while the rest of the project still loads.
SCENARIO("play list items with a dangling region_id are dropped on load", "[engine][playlist][json]")
{
    GIVEN("a project with one clip on one track")
    {
        TestEngine engine;
        const auto audioFile = createSlowSawTwoSecondsAudioFile();
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

        auto container = engine->getAudioTrackContainer();
        auto playList = container->getAudioTrack(0)->getPlayListContainer();
        REQUIRE(playList->getPlayListItems().size() == 1);
        auto item = playList->getPlayListItem(0);
        REQUIRE_FALSE(item->getVoiceSources().empty());

        json project;
        REQUIRE(container->writeToJson(project));
        auto& items = project["audio_tracks"][0]["play_list_vector"];
        REQUIRE(items.size() == 1);

        const auto requireOnlyValidItems = [&] (size_t expectedCount)
        {
            auto loaded = container->getAudioTrack(0)->getPlayListContainer();
            REQUIRE(loaded->getPlayListItems().size() == expectedCount);
            for (const auto& loadedItem : loaded->getPlayListItems())
                REQUIRE(loadedItem->getRegion() != nullptr);

            // the scheduler walks every item's region - must not trip
            engine->getPlayListScheduler()->commitPlayListData();
        };

        WHEN("a second item references a region that doesn't exist")
        {
            auto dangling = items[0];
            dangling["region_id"] = 999;
            dangling["position_clocks"] = dangling.value("position_clocks", 0.0) + 1.0e6;
            items.push_back(dangling);

            THEN("reloading into the existing graph keeps only the valid clip")
            {
                REQUIRE(container->readFromJson(project, false));
                requireOnlyValidItems(1);
                REQUIRE(container->getAudioTrack(0)->getPlayListContainer()->getPlayListItem(0) == item);
            }

            THEN("rebuilding the graph from it keeps only the valid clip")
            {
                REQUIRE(container->readFromJson(project, true));
                requireOnlyValidItems(1);
            }
        }

        WHEN("the existing item is re-read with a region that doesn't exist")
        {
            items[0]["region_id"] = 999;

            THEN("the item reports failure and releases its voice sources")
            {
                REQUIRE_FALSE(item->readFromJson(items[0], false));
                REQUIRE(item->getRegion() == nullptr);
                REQUIRE(item->getVoiceSources().empty());
            }

            THEN("the play list drops it")
            {
                REQUIRE(container->readFromJson(project, false));
                requireOnlyValidItems(0);
                REQUIRE(item->getVoiceSources().empty());
            }
        }
    }
}
