//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/AudioSources/VoiceSource.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Undo/UndoableEdit.h"
#include "Engine/Undo/UndoablePlayListItemAction.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Group/ResourceGroup.h"

#include "TestUtils.h"
#include "TestEngine.h"

// A clip drag (move, trim, stretch) records a clip-only undo step. The old
// container snapshot replayed the whole project on every drop, and each
// clip's JSON reload recreated its voice sources - a DSP spike per drop and
// a restart of clips that were playing.

using namespace audium;

SCENARIO("clip drags undo without rebuilding the clips", "[engine][undo][playlist]")
{
    GIVEN("a project with one clip on one track")
    {
        // the change message the undo step posts to the scheduler needs a
        // message manager to queue it; the fixture brings one up per pass
        TestEngine engine;
        const auto audioFile = createSlowSawTwoSecondsAudioFile();
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

        auto container = engine->getAudioTrackContainer();
        auto track = container->getAudioTrack(0);
        REQUIRE(track != nullptr);
        auto playList = track->getPlayListContainer();
        auto item = playList->getPlayListItem(0);
        REQUIRE(item != nullptr);
        REQUIRE_FALSE(item->getVoiceSources().empty());

        const auto voiceSourcesBefore = item->getVoiceSources();
        const auto positionBefore = item->getAbsolutePosition(clocks);
        const auto regionBefore = item->getRegionData(clocks);
        auto undoManager = container->getUndoManager();
        const auto undoableBefore = undoManager->canUndo();

        WHEN("the clip is moved as an undo step")
        {
            auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                std::vector<std::shared_ptr<PlayListItem>>{ item });
            item->moveAbsolutePosition(1000.0, clocks);
            action->storeNewState();
            REQUIRE_FALSE(action->isNoOp());
            undoManager->perform(action.release(), "Move Clip");

            THEN("the clip's voice sources are the same objects as before")
            {
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(positionBefore + 1000.0));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
            }

            THEN("the scheduler republishes its clip snapshot when the change message lands")
            {
                // the audio thread plays the committed snapshot, not the items;
                // total length is recomputed on commit, and nothing has committed
                // since the file was opened, so a match proves the republish
                auto scheduler = engine->getPlayListScheduler();
                REQUIRE(scheduler->getTotalLength(clocks) != Catch::Approx(track->getTotalLength(clocks)));

                container->dispatchPendingMessages();
                REQUIRE(scheduler->getTotalLength(clocks) == Catch::Approx(track->getTotalLength(clocks)));

                undoManager->undo();
                container->dispatchPendingMessages();
                REQUIRE(scheduler->getTotalLength(clocks) == Catch::Approx(track->getTotalLength(clocks)));
                REQUIRE(track->getTotalLength(clocks) < positionBefore + 1000.0 + regionBefore.getLength());
            }

            THEN("undo moves it back and redo forward, still without a rebuild")
            {
                REQUIRE(undoManager->canUndo());
                undoManager->undo();
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(positionBefore));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);

                undoManager->redo();
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(positionBefore + 1000.0));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
            }
        }

        WHEN("the clip is trimmed and stretched as one undo step")
        {
            auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                std::vector<std::shared_ptr<PlayListItem>>{ item });
            item->moveAbsoluteStartPosition(250.0, clocks);
            item->setSpeedRatio(1.5);
            action->storeNewState();
            undoManager->perform(action.release(), "Stretch Clip");

            THEN("undo restores the region window and the speed")
            {
                REQUIRE(item->getRegionData(clocks).getStart() == Catch::Approx(regionBefore.getStart() + 250.0));
                REQUIRE(item->getSpeedRatio() == Catch::Approx(1.5));

                undoManager->undo();
                REQUIRE(item->getRegionData(clocks).getStart() == Catch::Approx(regionBefore.getStart()));
                REQUIRE(item->getRegionData(clocks).getLength() == Catch::Approx(regionBefore.getLength()));
                REQUIRE(item->getSpeedRatio() == Catch::Approx(1.0));
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(positionBefore));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
            }
        }

        WHEN("a drag ends without changing anything")
        {
            auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                std::vector<std::shared_ptr<PlayListItem>>{ item });
            action->storeNewState();

            THEN("the step reports itself as a no-op")
            {
                REQUIRE(action->isNoOp());
                REQUIRE(undoManager->canUndo() == undoableBefore);
            }
        }

        WHEN("a second clip follows the first and the first is moved past it")
        {
            const auto length = item->getAbsolutePositionRange(clocks).getLength();
            auto second = playList->createPlayListItemAtPositionUI(item->getRegion(),
                                                                   positionBefore + length,
                                                                   clocks);
            REQUIRE(second != nullptr);
            second->init();
            REQUIRE(playList->getPlayListItem(0) == item);
            REQUIRE(playList->getPlayListItem(1) == second);

            auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                std::vector<std::shared_ptr<PlayListItem>>{ item });
            item->setAbsolutePosition(positionBefore + 2.0 * length, clocks);
            playList->sortByPosition();
            action->storeNewState();
            undoManager->perform(action.release(), "Move Clip");

            THEN("the playlist order follows the move and undo restores it")
            {
                REQUIRE(playList->getPlayListItem(0) == second);
                REQUIRE(playList->getPlayListItem(1) == item);

                undoManager->undo();
                REQUIRE(playList->getPlayListItem(0) == item);
                REQUIRE(playList->getPlayListItem(1) == second);
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(positionBefore));

                undoManager->redo();
                REQUIRE(playList->getPlayListItem(0) == second);
                REQUIRE(playList->getPlayListItem(1) == item);
            }
        }

        WHEN("a clip gain drag ends (onDragStart / onDragEnd)")
        {
            const auto gainBefore = item->getDynamics().getGain(0);
            item->onDragStart();
            item->getDynamics().setGain(0, 0.25, true);
            item->getDynamics().setGain(0, 0.5, true);
            item->onDragEnd("Set Clip Gain");

            THEN("one clip-only step takes the gain back, the voice sources untouched")
            {
                REQUIRE(item->getDynamics().getGain(0) == Catch::Approx(0.5));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
                undoManager->undo();
                REQUIRE(item->getDynamics().getGain(0) == Catch::Approx(gainBefore));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
                REQUIRE(undoManager->canUndo() == undoableBefore);
                undoManager->redo();
                REQUIRE(item->getDynamics().getGain(0) == Catch::Approx(0.5));
            }
        }

        WHEN("a fade handle drag ends")
        {
            const auto fadeBefore = item->getDynamics().getFadeIn();
            item->onDragStart();
            item->getDynamics().setFadeIn(0.05);
            item->getDynamics().setFadeInCurve(1.0);
            item->onDragEnd("Fade In");
            REQUIRE(item->getDynamics().getFadeIn() != Catch::Approx(fadeBefore));

            THEN("undo restores the fade and its curve")
            {
                undoManager->undo();
                REQUIRE(item->getDynamics().getFadeIn() == Catch::Approx(fadeBefore));
                REQUIRE(item->getDynamics().getFadeInCurve() == Catch::Approx(ClipDynamics::defaultFadeCurve));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
            }
        }

        WHEN("a drag is cancelled")
        {
            const auto gainBefore = item->getDynamics().getGain(0);
            item->onDragStart();
            item->getDynamics().setGain(0, 0.1, true);
            item->onDragCancel();

            THEN("the old state is back and nothing reached the undo manager")
            {
                REQUIRE(item->getDynamics().getGain(0) == Catch::Approx(gainBefore));
                REQUIRE(undoManager->canUndo() == undoableBefore);
            }
        }

        WHEN("a stretch overlay session changes the mode and speed")
        {
            item->onDragStart();
            item->setStretchMode(StretchMode::Stretch);
            item->setSpeedRatio(1.25);
            item->onDragEnd("Stretch Clip");

            THEN("undo restores re-pitch mode and the speed")
            {
                REQUIRE(item->getStretchMode() == StretchMode::Stretch);
                undoManager->undo();
                REQUIRE(item->getStretchMode() == StretchMode::RePitch);
                REQUIRE(item->getSpeedRatio() == Catch::Approx(1.0));
                REQUIRE(item->getVoiceSources() == voiceSourcesBefore);
            }
        }

        WHEN("a drag session ends without a change")
        {
            item->onDragStart();
            item->onDragEnd("Set Clip Gain");

            THEN("no step is recorded")
            {
                REQUIRE(undoManager->canUndo() == undoableBefore);
            }
        }
    }
}

SCENARIO("trimming a clip whose region other clips share edits a private copy", "[engine][undo][playlist][region]")
{
    GIVEN("two clips playing the same region")
    {
        TestEngine engine;
        const auto audioFile = createSlowSawTwoSecondsAudioFile();
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

        auto container = engine->getAudioTrackContainer();
        auto playList = container->getAudioTrack(0)->getPlayListContainer();
        auto item = playList->getPlayListItem(0);
        REQUIRE(item != nullptr);

        const auto sharedRegion = item->getRegion();
        const auto regionBefore = item->getRegionData(clocks);
        const auto length = item->getAbsolutePositionRange(clocks).getLength();
        auto second = playList->createPlayListItemAtPositionUI(sharedRegion,
                                                               item->getAbsolutePosition(clocks) + length,
                                                               clocks);
        REQUIRE(second != nullptr);
        second->init();
        REQUIRE(second->getRegion() == sharedRegion);

        auto regions = sharedRegion->getResourceGroup()->getAudioRegionContainer();
        const auto numRegionsBefore = regions->getNumRegions();

        WHEN("the first clip detaches before its trim")
        {
            REQUIRE(playList->detachSharedRegion(*item));
            item->moveLength(-length / 4.0, clocks);

            THEN("it trims its own copy and the other clip keeps the shared region")
            {
                REQUIRE(item->getRegion() != sharedRegion);
                REQUIRE(item->getRegion()->getName() != sharedRegion->getName());
                REQUIRE(regions->getNumRegions() == numRegionsBefore + 1);
                REQUIRE(item->getRegionData(clocks).getLength() == Catch::Approx(regionBefore.getLength() * 0.75));
                REQUIRE(second->getRegion() == sharedRegion);
                REQUIRE(second->getRegionData(clocks) == regionBefore);
            }

            AND_WHEN("its copy is no longer shared")
            {
                THEN("a further trim does not copy again")
                {
                    REQUIRE_FALSE(playList->detachSharedRegion(*item));
                    REQUIRE(regions->getNumRegions() == numRegionsBefore + 1);
                }
            }
        }

        WHEN("the region is used by a single clip")
        {
            playList->deletePlayListItem(second.get(), false);

            THEN("there is nothing to detach")
            {
                REQUIRE_FALSE(playList->detachSharedRegion(*item));
                REQUIRE(item->getRegion() == sharedRegion);
                REQUIRE(regions->getNumRegions() == numRegionsBefore);
            }
        }

        WHEN("the detach and the trim are one undo step, as in a drag")
        {
            auto undoManager = container->getUndoManager();
            auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                std::vector<std::shared_ptr<PlayListItem>>{ item, second });
            REQUIRE(playList->detachSharedRegion(*item));
            const auto copy = item->getRegion();
            item->moveLength(-length / 4.0, clocks);
            action->storeNewState();
            REQUIRE_FALSE(action->isNoOp());
            undoManager->perform(action.release(), "Trim Clip");
            undoManager->beginNewTransaction();

            THEN("undo puts the clip back on the shared region and drops the copy")
            {
                undoManager->undo();
                REQUIRE(item->getRegion() == sharedRegion);
                REQUIRE(item->getRegionData(clocks) == regionBefore);
                REQUIRE(second->getRegionData(clocks) == regionBefore);
                REQUIRE(regions->getNumRegions() == numRegionsBefore);
                REQUIRE_FALSE(regions->containsAudioRegion(copy.get()));

                AND_THEN("redo brings the trimmed copy back")
                {
                    undoManager->redo();
                    REQUIRE(item->getRegion() == copy);
                    REQUIRE(regions->containsAudioRegion(copy.get()));
                    REQUIRE(regions->getNumRegions() == numRegionsBefore + 1);
                    REQUIRE(item->getRegionData(clocks).getLength() == Catch::Approx(regionBefore.getLength() * 0.75));
                    REQUIRE(second->getRegionData(clocks) == regionBefore);
                }
            }
        }
    }
}

SCENARIO("an open clip session does not keep the project alive", "[engine][undo][playlist][region]")
{
    GIVEN("a clip with a gain/fade session still open when the engine goes away")
    {
        std::weak_ptr<PlayListItem> itemWeak;
        std::weak_ptr<AudioRegion> regionWeak;
        {
            TestEngine engine;
            const auto audioFile = createSlowSawTwoSecondsAudioFile();
            REQUIRE(audioFile.existsAsFile());
            REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

            auto item = engine->getAudioTrackContainer()->getAudioTrack(0)->getPlayListContainer()->getPlayListItem(0);
            REQUIRE(item != nullptr);
            itemWeak = item;
            regionWeak = item->getRegion();

            // the session step lives in the item itself
            item->onDragStart();
            item->getDynamics().setGain(0, 0.5, true);
        }

        THEN("the clip and its region are released with the engine")
        {
            REQUIRE(itemWeak.expired());
            REQUIRE(regionWeak.expired());
        }
    }
}

// A step that adds or removes a track replays the whole project and replaces
// every clip and region object. A clip step recorded before it used to hold
// its clips by pointer only, found nothing when its turn came, and the undo
// manager dropped the history: after "move a clip, add a track" only the
// track could be undone.
SCENARIO("a clip step is still undoable after a step that rebuilt the clips", "[engine][undo][playlist][rebuild]")
{
    GIVEN("a project with two clips of one region on one track")
    {
        TestEngine engine;
        const auto audioFile = createSlowSawTwoSecondsAudioFile();
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

        auto container = engine->getAudioTrackContainer();
        auto undoManager = container->getUndoManager();
        undoManager->clearUndoHistory();

        // looked up afresh each time: the objects do not survive a rebuild
        auto playList = [&] { return container->getAudioTrack(0)->getPlayListContainer(); };
        auto clip = [&] (int index) { return playList()->getPlayListItem(index); };
        auto regions = [&] { return clip(0)->getRegion()->getResourceGroup()->getAudioRegionContainer(); };
        auto addTrack = [&]
        {
            REQUIRE(applyAsUndoableEdit(*container,
                                        [&] { return container->createNewAudioTrack("Second") != nullptr; },
                                        "New Track"));
        };

        const auto position = clip(0)->getAbsolutePosition(clocks);
        const auto length = clip(0)->getAbsolutePositionRange(clocks).getLength();
        const auto regionBefore = clip(0)->getRegionData(clocks);
        {
            auto second = playList()->createPlayListItemAtPositionUI(clip(0)->getRegion(), position + length, clocks);
            REQUIRE(second != nullptr);
            second->init();
        }
        const auto numRegionsBefore = regions()->getNumRegions();

        WHEN("the first clip is moved past the second and a track is added")
        {
            {
                auto item = clip(0);
                auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                    std::vector<std::shared_ptr<PlayListItem>>{ item });
                item->setAbsolutePosition(position + 2.0 * length, clocks);
                playList()->sortByPosition();
                action->storeNewState();
                REQUIRE(undoManager->perform(action.release(), "Move Clip"));
                undoManager->beginNewTransaction();
            }
            addTrack();
            REQUIRE(container->getNumItems() == 2);

            THEN("both steps undo and redo")
            {
                REQUIRE(undoManager->undo());
                REQUIRE(container->getNumItems() == 1);
                REQUIRE(clip(0)->getAbsolutePosition(clocks) == Catch::Approx(position + length));
                REQUIRE(clip(1)->getAbsolutePosition(clocks) == Catch::Approx(position + 2.0 * length));

                REQUIRE(undoManager->canUndo());
                REQUIRE(undoManager->undo());
                REQUIRE(playList()->getNumItems() == 2);
                REQUIRE(clip(0)->getAbsolutePosition(clocks) == Catch::Approx(position).margin(1.0e-9));
                REQUIRE(clip(1)->getAbsolutePosition(clocks) == Catch::Approx(position + length));

                REQUIRE(undoManager->redo());
                REQUIRE(clip(0)->getAbsolutePosition(clocks) == Catch::Approx(position + length));
                REQUIRE(clip(1)->getAbsolutePosition(clocks) == Catch::Approx(position + 2.0 * length));

                REQUIRE(undoManager->redo());
                REQUIRE(container->getNumItems() == 2);
                REQUIRE(clip(1)->getAbsolutePosition(clocks) == Catch::Approx(position + 2.0 * length));

                // and once more all the way back, across the rebuilds of the redo
                REQUIRE(undoManager->undo());
                REQUIRE(undoManager->undo());
                REQUIRE(container->getNumItems() == 1);
                REQUIRE(clip(0)->getAbsolutePosition(clocks) == Catch::Approx(position).margin(1.0e-9));
                REQUIRE(clip(1)->getAbsolutePosition(clocks) == Catch::Approx(position + length));
            }
        }

        WHEN("the first clip is trimmed on a private copy of the region and a track is added")
        {
            {
                auto item = clip(0);
                auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                    std::vector<std::shared_ptr<PlayListItem>>{ item, clip(1) });
                REQUIRE(playList()->detachSharedRegion(*item));
                item->moveLength(-length / 4.0, clocks);
                action->storeNewState();
                REQUIRE(undoManager->perform(action.release(), "Trim Clip"));
                undoManager->beginNewTransaction();
            }
            REQUIRE(regions()->getNumRegions() == numRegionsBefore + 1);
            addTrack();

            THEN("undo drops the copy again and redo brings it back")
            {
                REQUIRE(undoManager->undo());
                REQUIRE(undoManager->undo());
                REQUIRE(container->getNumItems() == 1);
                REQUIRE(regions()->getNumRegions() == numRegionsBefore);
                REQUIRE(clip(0)->getRegion() == clip(1)->getRegion());
                REQUIRE(clip(0)->getRegionData(clocks) == regionBefore);
                REQUIRE(clip(1)->getRegionData(clocks) == regionBefore);

                REQUIRE(undoManager->redo());
                REQUIRE(regions()->getNumRegions() == numRegionsBefore + 1);
                REQUIRE(clip(0)->getRegion() != clip(1)->getRegion());
                REQUIRE(regions()->containsAudioRegion(clip(0)->getRegion().get()));
                REQUIRE(clip(0)->getRegionData(clocks).getLength() == Catch::Approx(regionBefore.getLength() * 0.75));
                REQUIRE(clip(1)->getRegionData(clocks) == regionBefore);

                REQUIRE(undoManager->redo());
                REQUIRE(container->getNumItems() == 2);
                REQUIRE(regions()->getNumRegions() == numRegionsBefore + 1);
            }
        }

        WHEN("a clip is moved, a clip appears in front of it without a step, and a track is added")
        {
            {
                auto item = clip(1);
                auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                    std::vector<std::shared_ptr<PlayListItem>>{ item });
                item->setAbsolutePosition(position + 3.0 * length, clocks);
                action->storeNewState();
                REQUIRE(undoManager->perform(action.release(), "Move Clip"));
                undoManager->beginNewTransaction();
            }
            // as a recording puts its take in: no undo step, and every
            // clip behind it has another play list index from now on
            auto regionData = regionBefore;
            regionData.setLength(0.25 * length);
            auto take = regions()->createRegion(regions()->getUniqueName(clip(0)->getRegion()->getName()),
                                                regionData,
                                                container->getAudioTrack(0),
                                                clip(0)->getRegion()->getResourceGroup(),
                                                clip(0)->getRegion(),
                                                clocks);
            REQUIRE(playList()->createPlayListItemAtPositionUI(take, position + 1.25 * length, clocks) != nullptr);
            REQUIRE(playList()->getNumItems() == 3);
            addTrack();

            THEN("the move is not written onto the clip that took its place")
            {
                REQUIRE(undoManager->undo());   // the track
                REQUIRE(container->getNumItems() == 1);
                std::vector<double> positions;
                for (int i = 0; i < 3; ++i)
                    positions.push_back(clip(i)->getAbsolutePosition(clocks));

                // the step finds another clip at its place, fails, and
                // the undo manager drops the history
                undoManager->undo();
                for (int i = 0; i < 3; ++i)
                    REQUIRE(clip(i)->getAbsolutePosition(clocks) == Catch::Approx(positions[static_cast<size_t>(i)]));
                REQUIRE_FALSE(undoManager->canUndo());
            }
        }

        WHEN("the project is read while a drag is still open")
        {
            auto item = clip(0);
            auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                std::vector<std::shared_ptr<PlayListItem>>{ item, clip(1) });

            // an edit that keeps the clip objects (an agent's, say) lands
            // between the start of the drag and its end
            REQUIRE(applyAsUndoableEdit(*container, [] { return true; }, "Other Edit", false));
            REQUIRE(clip(0) == item);

            REQUIRE(playList()->detachSharedRegion(*item));
            item->moveLength(-length / 4.0, clocks);
            item->setAbsolutePosition(position + 3.0 * length, clocks);
            playList()->sortByPosition();
            action->storeNewState();
            REQUIRE(undoManager->perform(action.release(), "Trim Clip"));
            undoManager->beginNewTransaction();
            REQUIRE(regions()->getNumRegions() == numRegionsBefore + 1);

            THEN("the step still works on the clips under the mouse and undoes cleanly")
            {
                REQUIRE(clip(1) == item);
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(position + 3.0 * length));

                REQUIRE(undoManager->undo());
                REQUIRE(clip(0) == item);
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(position).margin(1.0e-9));
                REQUIRE(item->getRegionData(clocks) == regionBefore);
                REQUIRE(clip(0)->getRegion() == clip(1)->getRegion());
                REQUIRE(regions()->getNumRegions() == numRegionsBefore);
                REQUIRE(regions()->containsAudioRegion(item->getRegion().get()));

                REQUIRE(undoManager->redo());
                REQUIRE(item->getAbsolutePosition(clocks) == Catch::Approx(position + 3.0 * length));
                REQUIRE(regions()->getNumRegions() == numRegionsBefore + 1);
            }
        }

        WHEN("a track is added first and the trim on a private copy follows")
        {
            addTrack();
            {
                auto item = clip(0);
                auto action = std::make_unique<UndoablePlayListItemAction>(*container,
                    std::vector<std::shared_ptr<PlayListItem>>{ item, clip(1) });
                REQUIRE(playList()->detachSharedRegion(*item));
                item->moveLength(-length / 4.0, clocks);
                action->storeNewState();
                REQUIRE(undoManager->perform(action.release(), "Trim Clip"));
                undoManager->beginNewTransaction();
            }

            THEN("the copy comes back on redo although the track step rebuilt everything in between")
            {
                REQUIRE(undoManager->undo());
                REQUIRE(undoManager->undo());
                REQUIRE(container->getNumItems() == 1);
                REQUIRE(regions()->getNumRegions() == numRegionsBefore);

                REQUIRE(undoManager->redo());
                REQUIRE(container->getNumItems() == 2);
                REQUIRE(undoManager->redo());
                REQUIRE(regions()->getNumRegions() == numRegionsBefore + 1);
                REQUIRE(clip(0)->getRegion() != clip(1)->getRegion());
                REQUIRE(regions()->containsAudioRegion(clip(0)->getRegion().get()));
                REQUIRE(clip(0)->getRegionData(clocks).getLength() == Catch::Approx(regionBefore.getLength() * 0.75));
                REQUIRE(clip(1)->getRegionData(clocks) == regionBefore);

                // the copy the redo made is part of the project like any other
                REQUIRE(undoManager->undo());
                REQUIRE(regions()->getNumRegions() == numRegionsBefore);
                REQUIRE(clip(0)->getRegion() == clip(1)->getRegion());
            }
        }
    }
}
