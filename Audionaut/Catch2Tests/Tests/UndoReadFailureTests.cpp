//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>

#include "Engine/Factory/AudiumFactory.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/Undo/UndoableEdit.h"

#include "TestUtils.h"
#include "TestEngine.h"

// A container undo step re-reads its stored state with a rebuild, which
// opens every media file anew. A file that has gone in the meantime does not
// fail the step: its resource comes back missing, and the clip stays.

using namespace audium;

SCENARIO("an undoable edit made while a media file is gone keeps the clip, with its file missing", "[engine][undo][container][missing]")
{
    GIVEN("a project with one clip on one track")
    {
        TestEngine engine;
        const auto audioFile = createSlowSawTwoSecondsAudioFile();
        REQUIRE(audioFile.existsAsFile());
        REQUIRE(engine->getProjectFileStore()->open(audioFile, nullptr));

        auto container = engine->getAudioTrackContainer();
        auto track = container->getAudioTrack(0);
        REQUIRE(track != nullptr);

        auto groups = track->getResourceGroups();
        REQUIRE_FALSE(groups.empty());
        auto resources = groups[0]->getAudioResources();
        REQUIRE_FALSE(resources.empty());
        const auto mediaFile = resources[0]->getLocalFile();
        REQUIRE(mediaFile.existsAsFile());
        const auto movedAway = mediaFile.getSiblingFile(mediaFile.getFileName() + ".moved");
        resources.clear();
        groups.clear();

        auto undoManager = container->getUndoManager();
        undoManager->clearUndoHistory();

        auto isMissing = [&]
        {
            const auto current = container->getAudioTrack(0)->getAudioResources();
            REQUIRE_FALSE(current.empty());
            return current[0]->isMissing();
        };

        WHEN("the edit's media file disappears before the recorded state is applied")
        {
            // perform() re-reads the new snapshot with a rebuild, which
            // re-opens every media file
            const auto applied = applyAsUndoableEdit(*container, [&]
            {
                return mediaFile.moveFileTo(movedAway);
            }, "Vanishing Edit");

            THEN("the edit is recorded and the file's resource is missing")
            {
                REQUIRE(applied);
                REQUIRE(undoManager->canUndo());
                REQUIRE(isMissing());
                REQUIRE(container->getAudioTrack(0)->getPlayListContainer()->getPlayListItems().size() == 1);

                AND_THEN("once the file is back, undo opens it again")
                {
                    REQUIRE(movedAway.moveFileTo(mediaFile));
                    REQUIRE(undoManager->undo());
                    REQUIRE_FALSE(isMissing());
                }
            }

            if (movedAway.existsAsFile())
                movedAway.moveFileTo(mediaFile);
        }

        track = nullptr;
        container = nullptr;
    }
}
