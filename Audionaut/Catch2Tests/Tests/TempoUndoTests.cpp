//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Link/LinkAudioDevice.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Undo/UndoableTempoAction.h"

#include "TestUtils.h"
#include "TestEngine.h"

// A tempo set in the header is an undo step of its own. The tempo is not
// part of the track container, so no container snapshot carries it: before
// this step existed, a tempo change could not be taken back at all.

using namespace audium;

SCENARIO("a tempo change is an undo step", "[engine][undo][tempo]")
{
    GIVEN("a project at 120 bpm with a clip one bar in")
    {
        TestEngine engine;
        const auto audioFile = createSlowSawTwoSecondsAudioFile();
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

        auto container = engine->getAudioTrackContainer();
        auto tempoProvider = container->getTempoProvider();
        auto undoManager = container->getUndoManager();
        REQUIRE(tempoProvider->getTempo() == Catch::Approx(120.0));

        auto item = container->getAudioTrack(0)->getPlayListContainer()->getPlayListItem(0);
        REQUIRE(item != nullptr);
        item->setAbsolutePosition(TempoProvider::barsToClocks(1.0), audium::clocks);
        const auto startAt120 = item->getAbsolutePosition(audium::seconds);
        REQUIRE(startAt120 == Catch::Approx(2.0));

        // what the header does once a tempo edit is through
        auto setTempo = [&](double tempo) {
            const auto before = tempoProvider->getTempo();
            tempoProvider->setTempo(tempo);
            undoManager->beginNewTransaction();
            REQUIRE(undoManager->perform(new UndoableTempoAction(tempoProvider, before, tempo), "Set Tempo"));
        };

        WHEN("the tempo is set to 60")
        {
            setTempo(60.0);

            THEN("the clip, placed in bars, starts twice as late")
            {
                REQUIRE(tempoProvider->getTempo() == Catch::Approx(60.0));
                REQUIRE(undoManager->getUndoDescription() == "Set Tempo");
                REQUIRE(item->getAbsolutePosition(audium::seconds) == Catch::Approx(2.0 * startAt120));
            }

            AND_WHEN("the step is undone")
            {
                REQUIRE(undoManager->undo());

                THEN("tempo and clip are where they were")
                {
                    REQUIRE(tempoProvider->getTempo() == Catch::Approx(120.0));
                    REQUIRE(item->getAbsolutePosition(audium::seconds) == Catch::Approx(startAt120));
                }

                AND_WHEN("it is redone")
                {
                    REQUIRE(undoManager->redo());

                    THEN("the tempo is 60 again")
                    {
                        REQUIRE(tempoProvider->getTempo() == Catch::Approx(60.0));
                    }
                }
            }

            AND_WHEN("it is set once more and both steps are undone")
            {
                setTempo(90.0);
                REQUIRE(undoManager->undo());

                THEN("each step goes back to the tempo before it")
                {
                    REQUIRE(tempoProvider->getTempo() == Catch::Approx(60.0));
                    REQUIRE(undoManager->undo());
                    REQUIRE(tempoProvider->getTempo() == Catch::Approx(120.0));
                }
            }

            AND_WHEN("Link is switched on and the step is undone")
            {
                auto* link = engine->getLinkAudioDevice()->getLinkEngine();
                link->enableLink(true);
                REQUIRE(tempoProvider->isLinkEnabled());
                const auto undone = undoManager->undo();
                link->enableLink(false);

                THEN("the tempo stays the Link session's")
                {
                    REQUIRE(undone);
                    REQUIRE(tempoProvider->getTempo() == Catch::Approx(60.0));
                }
            }
        }
    }
}
