#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Export/AudioExporter.h"
#include "Engine/Export/ExportAudioConfig.h"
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

namespace
{

// A new item in front of the one with this index, behind the last one for
// an index past the end: how most of these tests say where an item goes.
std::shared_ptr<PlayListItem> insertAtIndex (const std::shared_ptr<PlayListContainer>& playList,
                                             std::shared_ptr<AudioRegion> region,
                                             int index)
{
    if (index >= playList->getNumItems())
        return playList->createPlayListItemUI(region, PlayListPlace::afterItem, playList->getNumItems() - 1);

    return playList->createPlayListItemUI(region, PlayListPlace::beforeItem, index);
}

// The same for a move of the item at currentIndex.
bool moveBefore (const std::shared_ptr<PlayListContainer>& playList, int currentIndex, int index)
{
    if (index >= playList->getNumItems())
        return playList->movePlayListItem(currentIndex, PlayListPlace::afterItem, playList->getNumItems() - 1);

    return playList->movePlayListItem(currentIndex, PlayListPlace::beforeItem, index);
}

} // namespace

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
            auto second = insertAtIndex(playList, region, playList->getNumItems());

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
            auto inserted = insertAtIndex(playList, region, 0);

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
                before.push_back(insertAtIndex(playList, shortRegion, playList->getNumItems()));
            REQUIRE(playList->getNumItems() == 4);
            REQUIRE(before[1]->getAbsolutePosition(clocks) == Catch::Approx(length));
            REQUIRE(before[2]->getAbsolutePosition(clocks) == Catch::Approx(length + shortLength));
            REQUIRE(before[3]->getAbsolutePosition(clocks) == Catch::Approx(length + 2.0 * shortLength));

            auto inserted = insertAtIndex(playList, region, 1);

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

        WHEN("the play list is a clip, a gap, and two clips back to back") {
            // the first clip, a gap of half its length, then two more
            auto regions = region->getResourceGroup()->getAudioRegionContainer();
            const auto shortLength = 0.25 * length;
            auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                     juce::Range<double>(0.0, shortLength),
                                                     track,
                                                     region->getResourceGroup(),
                                                     region,
                                                     clocks);
            REQUIRE(shortRegion != nullptr);
            auto second = playList->createPlayListItemAtPositionUI(region, 1.5 * length, clocks);
            auto third = insertAtIndex(playList, region, 2);
            REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));

            AND_WHEN("an item shorter than the gap is placed into it") {
                auto inserted = playList->createPlayListItemUI(shortRegion, PlayListPlace::intoGapBeforeItem, 1);

                THEN("it takes the gap's place: the clips behind move left and follow it") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(1.25 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.25 * length));
                    REQUIRE(playList->sortedByPosition());
                }
            }

            AND_WHEN("an item longer than the gap is placed into it") {
                auto inserted = playList->createPlayListItemUI(region, PlayListPlace::intoGapBeforeItem, 1);

                THEN("the clips behind the gap move right by what it lacks") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                    REQUIRE(playList->sortedByPosition());
                }
            }

            AND_WHEN("an item is placed behind the clip in front of the gap") {
                auto inserted = playList->createPlayListItemUI(shortRegion, PlayListPlace::afterItem, 0);

                THEN("it follows that clip, the gap shrinks and nothing moves") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));
                }
            }

            AND_WHEN("an item longer than the gap is placed behind the clip in front of it") {
                auto inserted = playList->createPlayListItemUI(region, PlayListPlace::afterItem, 0);

                THEN("the gap is used up and the clips behind move right by what it lacks") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                }
            }

            AND_WHEN("an item is placed in front of the clip behind the gap") {
                auto inserted = playList->createPlayListItemUI(shortRegion, PlayListPlace::beforeItem, 1);

                THEN("it ends where that clip starts, the gap shrinks and nothing moves") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(1.25 * length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));
                    REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                }
            }

            AND_WHEN("an item longer than the gap is placed in front of the clip behind it") {
                auto inserted = playList->createPlayListItemUI(region, PlayListPlace::beforeItem, 1);

                THEN("the gap is used up and the clips behind move right by what it lacks") {
                    REQUIRE(playList->getPlayListItem(1) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                }
            }

            AND_WHEN("a further clip sits behind a second gap and an item is placed behind the first clip") {
                auto fourth = playList->createPlayListItemAtPositionUI(region, 6.0 * length, clocks);
                REQUIRE(playList->getPlayListItem(3) == fourth);
                playList->createPlayListItemUI(region, PlayListPlace::afterItem, 0);

                THEN("everything behind moves by what the first gap lacks and the second keeps its width") {
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                    REQUIRE(fourth->getAbsolutePosition(clocks) == Catch::Approx(6.5 * length));
                }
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

            auto inserted = insertAtIndex(playList, shortRegion, 1);

            THEN("the clips behind it move as one and keep their overlap") {
                REQUIRE(playList->getPlayListItem(1) == inserted);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(0.75 * length));
                REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(third->getAbsolutePosition(clocks) == Catch::Approx(1.75 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        // Behind no item is the begin of the timeline. It used to put the
        // item there without making way for it.
        WHEN("an item is placed behind no item, and the first clip starts at the begin") {
            auto inserted = playList->createPlayListItemUI(region, PlayListPlace::afterItem, -1);

            THEN("it takes the start and the clip moves behind it") {
                REQUIRE(playList->getPlayListItem(0) == inserted);
                REQUIRE(playList->getPlayListItem(1) == first);
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("the first clip leaves room in front of it") {
            first->setAbsolutePosition(2.0 * length, clocks);
            auto second = insertAtIndex(playList, region, playList->getNumItems());
            REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));

            AND_WHEN("an item is placed into that room") {
                auto inserted = playList->createPlayListItemUI(region, PlayListPlace::intoGapBeforeItem, 0);

                THEN("it starts at the begin of the timeline and the clips follow it") {
                    REQUIRE(playList->getPlayListItem(0) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                    REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                }
            }

            AND_WHEN("an item is placed behind no item") {
                auto inserted = playList->createPlayListItemUI(region, PlayListPlace::afterItem, -1);

                THEN("it starts at the begin of the timeline, the room shrinks and nothing moves") {
                    REQUIRE(playList->getPlayListItem(0) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                    REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                }
            }

            AND_WHEN("an item is placed in front of the first clip") {
                auto inserted = playList->createPlayListItemUI(region, PlayListPlace::beforeItem, 0);

                THEN("it ends where the clip starts and nothing moves") {
                    REQUIRE(playList->getPlayListItem(0) == inserted);
                    REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(first->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(second->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                }
            }
        }

        WHEN("an item is inserted in the middle of a long play list") {
            // long enough for a sort to leave its small-range path: the
            // new clip starts where the one it displaces starts and has to
            // stay in front of it
            std::vector<std::shared_ptr<PlayListItem>> before { first };
            for (int i = 1; i < 64; ++i)
                before.push_back(insertAtIndex(playList, region, playList->getNumItems()));

            auto inserted = insertAtIndex(playList, region, 32);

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
        auto b = insertAtIndex(playList, shortRegion, 1);
        auto c = insertAtIndex(playList, region, 2);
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
            moveBefore(playList, 2, 1);
            THEN("the order is A, C, B without a gap") { requireOrder({ a, c, b }); }
        }

        WHEN("C is moved before A") {
            moveBefore(playList, 2, 0);
            THEN("the order is C, A, B without a gap") { requireOrder({ c, a, b }); }
        }

        WHEN("B is moved before A") {
            moveBefore(playList, 1, 0);
            THEN("the order is B, A, C without a gap") { requireOrder({ b, a, c }); }
        }

        WHEN("A is moved before C") {
            moveBefore(playList, 0, 2);
            THEN("the order is B, A, C without a gap") { requireOrder({ b, a, c }); }
        }

        WHEN("A is moved to the end") {
            moveBefore(playList, 0, 3);
            THEN("the order is B, C, A without a gap") { requireOrder({ b, c, a }); }
        }

        WHEN("B is moved to the end") {
            moveBefore(playList, 1, 3);
            THEN("the order is A, C, B without a gap") { requireOrder({ a, c, b }); }
        }

        WHEN("a clip is moved to where it already is") {
            moveBefore(playList, 1, 1);
            moveBefore(playList, 1, 2);
            THEN("nothing changes") { requireOrder({ a, b, c }); }
        }

        WHEN("a fourth clip sits behind a gap") {
            // A, B, C back to back, a gap, D
            auto d = playList->createPlayListItemAtPositionUI(shortRegion, 4.0 * length, clocks);
            REQUIRE(playList->getPlayListItem(3) == d);
            const auto gap = d->getAbsolutePosition(clocks) - c->getAbsolutePositionRange(clocks).getEnd();
            REQUIRE(gap > length);

            AND_WHEN("A is moved into the gap") {
                REQUIRE(playList->movePlayListItem(0, PlayListPlace::intoGapBeforeItem, 3));

                THEN("B and C close up, A follows C, and D follows A") {
                    REQUIRE(playList->getPlayListItem(0) == b);
                    REQUIRE(playList->getPlayListItem(1) == c);
                    REQUIRE(playList->getPlayListItem(2) == a);
                    REQUIRE(playList->getPlayListItem(3) == d);
                    REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                    REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(shortLength));
                    REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(shortLength + length));
                    REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(shortLength + 2.0 * length));
                }
            }

            AND_WHEN("A is moved behind C, in front of the gap") {
                REQUIRE(playList->movePlayListItem(0, PlayListPlace::afterItem, 2));

                THEN("B and C close up, A follows C and takes its length from the gap") {
                    REQUIRE(playList->getPlayListItem(2) == a);
                    REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(shortLength + length));
                    REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                    REQUIRE(d->getAbsolutePosition(clocks) - a->getAbsolutePositionRange(clocks).getEnd()
                            == Catch::Approx(gap - length));
                }
            }

            AND_WHEN("A is moved in front of D, behind the gap") {
                REQUIRE(playList->movePlayListItem(0, PlayListPlace::beforeItem, 3));

                THEN("B and C close up, A ends where D starts and takes its length from the gap") {
                    REQUIRE(playList->getPlayListItem(2) == a);
                    REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(shortLength));
                    REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                    REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
                    REQUIRE(a->getAbsolutePosition(clocks) - c->getAbsolutePositionRange(clocks).getEnd()
                            == Catch::Approx(gap - length));
                }
            }

            AND_WHEN("D is moved into the gap in front of itself") {
                REQUIRE(playList->movePlayListItem(3, PlayListPlace::intoGapBeforeItem, 3));

                THEN("it follows C") {
                    REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(c->getAbsolutePositionRange(clocks).getEnd()));
                    REQUIRE(playList->getPlayListItem(3) == d);
                }
            }

            AND_WHEN("C, which sits in front of the gap, is moved in front of D behind it") {
                // C ends up further right, at D's start less its length
                REQUIRE(playList->movePlayListItem(2, PlayListPlace::beforeItem, 3));

                THEN("the move is reported although C keeps its index") {
                    REQUIRE(playList->getPlayListItem(2) == c);
                    REQUIRE(c->getAbsolutePositionRange(clocks).getEnd() == Catch::Approx(d->getAbsolutePosition(clocks)));
                }
            }

            AND_WHEN("a clip is moved in front of or behind itself") {
                THEN("nothing changes") {
                    REQUIRE_FALSE(playList->movePlayListItem(1, PlayListPlace::beforeItem, 1));
                    REQUIRE_FALSE(playList->movePlayListItem(1, PlayListPlace::afterItem, 1));
                    REQUIRE_FALSE(playList->movePlayListItem(1, PlayListPlace::afterItem, 0));
                    REQUIRE_FALSE(playList->movePlayListItem(1, PlayListPlace::beforeItem, 2));
                    REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(length));
                    REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(4.0 * length));
                }
            }
        }

        WHEN("a fourth clip sits behind a gap and B is moved before A") {
            auto d = playList->createPlayListItemAtPositionUI(shortRegion, 4.0 * length, clocks);
            REQUIRE(playList->getPlayListItem(3) == d);
            moveBefore(playList, 1, 0);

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

// A move that leaves the moved clip where it was can still change the play
// list: the clips behind it took up the gap it was dropped next to. That
// has to be reported, or the change gets no undo step.
SCENARIO("a row move reports every change it makes", "[engine][playlist][move]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("A and B back to back, a gap as long as B, then C") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto a = playList->getPlayListItem(0);
        auto region = a->getRegion();
        const auto length = a->getDurationTime(clocks);
        auto b = insertAtIndex(playList, region, 1);
        auto c = playList->createPlayListItemAtPositionUI(region, 3.0 * length, clocks);
        REQUIRE(playList->getPlayListItem(2) == c);

        WHEN("B is moved in front of C") {
            const auto changed = playList->movePlayListItem(1, PlayListPlace::beforeItem, 2);

            THEN("B stays where it is, C follows it, and the move says so") {
                REQUIRE(playList->getPlayListItem(1) == b);
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
                REQUIRE(changed);
            }
        }

        WHEN("B is moved behind A, where it is") {
            THEN("nothing moves and the move says so") {
                REQUIRE_FALSE(playList->movePlayListItem(1, PlayListPlace::afterItem, 0));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(3.0 * length));
            }
        }
    }

    GIVEN("a short clip B inside a long clip A, and C behind A") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto a = playList->getPlayListItem(0);
        auto region = a->getRegion();
        const auto length = a->getDurationTime(clocks);
        auto regions = region->getResourceGroup()->getAudioRegionContainer();
        auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                 juce::Range<double>(0.0, 0.25 * length),
                                                 track,
                                                 region->getResourceGroup(),
                                                 region,
                                                 clocks);
        REQUIRE(shortRegion != nullptr);
        auto b = playList->createPlayListItemAtPositionUI(shortRegion, 0.25 * length, clocks);
        auto c = playList->createPlayListItemAtPositionUI(region, length, clocks);
        REQUIRE(playList->getPlayListItem(1) == b);
        REQUIRE(playList->getPlayListItem(2) == c);

        WHEN("B is moved to the end") {
            REQUIRE(playList->movePlayListItem(1, PlayListPlace::afterItem, 2));

            THEN("C stays behind A: B covered no time of its own") {
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
            }
        }

        // A covered time of its own on both sides of B. The part in front
        // of B is all that B has to come up by; C comes up by both.
        WHEN("A, which B lies in, is moved to the end") {
            REQUIRE(playList->movePlayListItem(0, PlayListPlace::afterItem, 2));

            THEN("B goes to the begin, C follows B and A follows C, without a gap") {
                REQUIRE(playList->getPlayListItem(0) == b);
                REQUIRE(playList->getPlayListItem(1) == c);
                REQUIRE(playList->getPlayListItem(2) == a);
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(0.0).margin(1.0e-9));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(0.25 * length));
                REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(1.25 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("an item is placed behind B") {
            auto inserted = playList->createPlayListItemUI(shortRegion, PlayListPlace::afterItem, 1);

            THEN("it goes behind A, which still covers the time behind B, and pushes C") {
                REQUIRE(inserted->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(1.25 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }
    }

    GIVEN("A, B and C, each starting a quarter before the end of the one in front") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto a = playList->getPlayListItem(0);
        auto region = a->getRegion();
        const auto length = a->getDurationTime(clocks);
        auto b = playList->createPlayListItemAtPositionUI(region, 0.75 * length, clocks);
        auto c = playList->createPlayListItemAtPositionUI(region, 1.75 * length, clocks);
        auto d = playList->createPlayListItemAtPositionUI(region, 2.75 * length, clocks);
        REQUIRE(playList->getPlayListItem(1) == b);

        WHEN("B is moved to the end") {
            REQUIRE(playList->movePlayListItem(1, PlayListPlace::afterItem, 3));

            THEN("C moves left only by the time B alone covered, and follows A") {
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(2.0 * length));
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
        auto b = insertAtIndex(playList, region, 1);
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

        // A clip moved onto a gap next to itself stays in its row. Taken
        // out of the list first, it left the gaps on its two sides as one,
        // went to the start of that and took both.
        WHEN("C is moved onto the gap behind itself") {
            REQUIRE(playList->movePlayListItem(2, PlayListPlace::intoGapBeforeItem, 3));

            THEN("C stays, D follows it and the gap in front of C keeps its width") {
                REQUIRE(playList->getPlayListItem(2) == c);
                REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(0.5 * length));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(4.5 * length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(5.5 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("C is moved onto the gap in front of itself") {
            REQUIRE(playList->movePlayListItem(2, PlayListPlace::intoGapBeforeItem, 2));

            THEN("C follows B and the gap behind C keeps its width") {
                REQUIRE(playList->getPlayListItem(2) == c);
                REQUIRE(a->getAbsolutePosition(clocks) == Catch::Approx(0.5 * length));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(2.5 * length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(5.0 * length));
                REQUIRE(playList->sortedByPosition());
            }
        }

        WHEN("B, which follows A directly, is moved onto a gap in front of itself") {
            THEN("there is none, and nothing moves") {
                REQUIRE_FALSE(playList->movePlayListItem(1, PlayListPlace::intoGapBeforeItem, 1));
                REQUIRE(b->getAbsolutePosition(clocks) == Catch::Approx(1.5 * length));
                REQUIRE(c->getAbsolutePosition(clocks) == Catch::Approx(4.5 * length));
                REQUIRE(d->getAbsolutePosition(clocks) == Catch::Approx(7.0 * length));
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

// A preview of a drop (previewMove, previewInsert) says where the clips
// would start without changing the play list. It has to say what the drop
// then does, for every place of a list with gaps, clips back to back and
// an overlap.
SCENARIO("a preview of a play list drop says what the drop does", "[engine][playlist][preview]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("clips with a gap in front, two back to back, a long gap, an overlap and a short gap") {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine->getAudioTrackContainer()->getAudioTrack(0);
        REQUIRE(track != nullptr);
        REQUIRE(track->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto region = playList->getPlayListItem(0)->getRegion();
        const auto length = playList->getPlayListItem(0)->getDurationTime(clocks);

        // a region of half the length, for clips that fit a gap the others do not
        auto resourceGroup = region->getResourceGroup();
        auto regions = resourceGroup->getAudioRegionContainer();
        const auto regionRange = region->getRegionData(clocks);
        auto shortRegion = regions->createRegion(regions->getUniqueName(region->getName()),
                                                 regionRange.withLength(0.5 * regionRange.getLength()),
                                                 track, resourceGroup, region, clocks);
        REQUIRE(shortRegion != nullptr);

        const std::vector<double> starts { 0.5 * length, 1.5 * length, 5.0 * length, 5.75 * length, 7.0 * length };
        playList->getPlayListItem(0)->setAbsolutePosition(starts[0], clocks);
        for (size_t i = 1; i < starts.size(); ++i)
            playList->createPlayListItemAtPositionUI(i == 4 ? shortRegion : region, starts[i], clocks);

        std::vector<std::shared_ptr<PlayListItem>> clips;
        for (int i = 0; i < static_cast<int>(starts.size()); ++i)
            clips.push_back(playList->getPlayListItem(i));
        const auto numClips = static_cast<int>(clips.size());

        auto restore = [&] {
            for (size_t i = 0; i < clips.size(); ++i)
                clips[i]->setAbsolutePosition(starts[i], clocks);
            playList->sortByPosition();
            for (size_t i = 0; i < clips.size(); ++i)
                REQUIRE(playList->getPlayListItem(static_cast<int>(i)) == clips[i]);
        };

        const auto places = { PlayListPlace::beforeItem, PlayListPlace::afterItem, PlayListPlace::intoGapBeforeItem };

        WHEN("a move is previewed and then made, for every clip and every place") {
            THEN("the clips start where the preview said, and the preview changed nothing") {
                for (auto current = 0; current < numClips; ++current) {
                    for (const auto place : places) {
                        for (auto target = 0; target < numClips; ++target) {
                            CAPTURE(current, static_cast<int>(place), target);

                            const auto preview = playList->previewMove(current, place, target);
                            REQUIRE(preview.size() == clips.size());
                            for (size_t i = 0; i < clips.size(); ++i) {
                                REQUIRE(playList->getPlayListItem(static_cast<int>(i)) == clips[i]);
                                REQUIRE(clips[i]->getAbsolutePosition(clocks) == starts[i]);
                            }

                            const auto moved = playList->movePlayListItem(current, place, target);
                            auto differs = false;
                            for (size_t i = 0; i < clips.size(); ++i) {
                                REQUIRE(clips[i]->getAbsolutePosition(clocks) == Catch::Approx(preview[i]).margin(1.0e-9));
                                differs = differs || std::abs(preview[i] - starts[i]) > 1.0e-6;
                            }
                            // a move may change the order alone, never the positions unseen
                            if (differs)
                                REQUIRE(moved);
                            REQUIRE(playList->sortedByPosition());

                            restore();
                        }
                    }
                }
            }
        }

        WHEN("an insert of one or two regions is previewed and then made, for every place") {
            THEN("the clips there were start where the preview said") {
                const std::vector<std::vector<std::shared_ptr<AudioRegion>>> drops {
                    { region }, { shortRegion }, { shortRegion, region }, { region, shortRegion, shortRegion }
                };

                for (const auto& drop : drops) {
                    std::vector<double> lengths;
                    for (const auto& dropped : drop)
                        lengths.push_back(dropped->getRegionData(clocks).getLength());

                    for (const auto firstPlace : places) {
                        for (auto target = 0; target < numClips; ++target) {
                            CAPTURE(drop.size(), static_cast<int>(firstPlace), target);

                            const auto preview = playList->previewInsert(lengths, firstPlace, target);
                            REQUIRE(preview.starts.size() == clips.size());
                            REQUIRE(preview.newStarts.size() == drop.size());
                            REQUIRE(playList->getPlayListItems().size() == clips.size());

                            // as AudioTrack::dropSelectedAudioRegions() places them
                            const auto added = playList->createPlayListItemsUI(drop, firstPlace, target);
                            REQUIRE(added.size() == drop.size());
                            REQUIRE(playList->sortedByPosition());

                            for (size_t i = 0; i < clips.size(); ++i)
                                REQUIRE(clips[i]->getAbsolutePosition(clocks) == Catch::Approx(preview.starts[i]).margin(1.0e-9));

                            // and the new ones, which the preview shows as well
                            for (size_t k = 0; k < added.size(); ++k)
                                REQUIRE(added[k]->getAbsolutePosition(clocks) == Catch::Approx(preview.newStarts[k]).margin(1.0e-9));

                            for (const auto& item : added)
                                REQUIRE(playList->deletePlayListItem(item.get(), false));
                            restore();
                        }
                    }
                }
            }
        }
    }
}

// A track shown before a drop makes it (the track list's preview of a drop
// below the last track) is drawn in the colour it will get. Asking for that
// must not take the colour: the track made next would get another.
SCENARIO("the colour of the next track can be looked at without taking it", "[engine][track][colour]")
{
    TestEngine engine;

    auto inFile = File(String(CURRENT_SOURCE_DIR) + String("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE(inFile.existsAsFile());

    GIVEN("a project with a track") {
        engine->getProjectSerializer()->createNewProject();
        auto tracks = engine->getAudioTrackContainer();

        WHEN("the colour of the next track is looked at twice") {
            const auto first = tracks->peekNewAudioTrackColours(1).front();
            const auto second = tracks->peekNewAudioTrackColours(1).front();

            THEN("it is the same, and the one the next track gets") {
                REQUIRE(first == second);
                REQUIRE(tracks->getNewAudioTrackColour() == first);
            }
        }

        WHEN("tracks are made one after the other") {
            THEN("each gets the colour that was looked at before it was made") {
                for (auto i = 0; i < 20; ++i) {
                    const auto expected = tracks->peekNewAudioTrackColours(1).front();
                    REQUIRE(tracks->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));
                    const auto made = tracks->getAudioTrack(tracks->getNumItems() - 1);
                    REQUIRE(made->getViewState().getColour() == expected);
                }
            }
        }

        WHEN("the colours of the next tracks are looked at") {
            THEN("the tracks get them in that order, also once the rotation comes round") {
                for (auto round = 0; round < 8; ++round) {
                    const auto expected = tracks->peekNewAudioTrackColours(3);
                    REQUIRE(expected.size() == 3);
                    REQUIRE(tracks->peekNewAudioTrackColours(3) == expected);

                    for (const auto& colour : expected) {
                        REQUIRE(tracks->addAudioFiles({ inFile.getFullPathName() }, 0.0, nullptr, false));
                        const auto made = tracks->getAudioTrack(tracks->getNumItems() - 1);
                        REQUIRE(made->getViewState().getColour() == colour);
                    }
                }
            }
        }
    }
}

// A deleted clip is usually still held by someone - the component that drew
// it, the selection, an undo step - so its voices cannot wait for the item
// to be destroyed: with no clip left in the scheduler's snapshot, nothing
// else would stop them before the clip's end.
SCENARIO("a clip deleted while it plays falls silent at once", "[engine][playlist][delete]")
{
    TestEngine engine;
    REQUIRE(engine.open(createSineAudioFile(440.0, 4.0)));

    // the reference a clip component keeps past the delete
    auto item = engine.track(0)->getPlayListContainer()->getPlayListItem(0);
    REQUIRE(item != nullptr);

    const auto bounceFile = testOutputDirectory().getChildFile("playlist-delete-while-playing.wav");
    constexpr double bounceSeconds = 4.0;

    auto config = std::make_shared<ExportAudioConfig>();
    config->fileName = bounceFile;
    config->sampleRate = 44100.0;
    config->blockSize = 512;
    config->numChannels = 1;
    config->positionSeconds = 0.0;
    config->lengthSeconds = bounceSeconds;

    engine->getPlayListScheduler()->commitPlayListData();

    WHEN("the selected clip is deleted one second into the render")
    {
        auto deleted = false;

        AudioExporter(*engine, config).bounce([&] (double progress) {
            if (! deleted && progress * bounceSeconds >= 1.0) {
                item->setSelected(true);
                engine->getAudioTrackContainer()->deleteSelectedObjects();
                // what the container's change message does in the app
                engine->getPlayListScheduler()->commitPlayListData();
                deleted = true;
            }
            return true;
        });

        REQUIRE(deleted);
        REQUIRE(engine.track(0)->getPlayListContainer()->getNumItems() == 0);

        THEN("it sounds up to the delete and not after it")
        {
            const auto buffer = audioFileToAudioBuffer(bounceFile);
            const auto rms = [&buffer] (double from, double to) {
                return buffer.getRMSLevel(0, static_cast<int>(from * 44100.0),
                                          static_cast<int>((to - from) * 44100.0));
            };
            REQUIRE(rms(0.2, 0.9) > 0.5);
            REQUIRE(rms(1.2, 3.9) < 0.001);
            REQUIRE(item->getVoiceSources().empty());
        }
    }
}
