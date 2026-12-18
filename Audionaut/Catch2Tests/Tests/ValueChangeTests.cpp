//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <JuceHeader.h>

#include "Engine/Effects/AuxBus.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Interface/Components/HeaderPanel/HeaderComponent.h"
#include "Interface/Components/MixerPanel/MixerContext.h"
#include "Interface/Components/MixerPanel/SendKnobComponent.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Interface/Widgets/audium_ListBox.h"

#include "TestEngine.h"

using namespace juce;
using Catch::Matchers::WithinAbs;

// A value that changes without a mouse drag: an arrow key reaches a slider as
// a plain change with no drag around it. The tests make that change the way
// the slider's key handler does, setValue with a synchronous notification.

namespace
{
    /// The slider with this title somewhere under the component.
    Slider* sliderTitled (Component& parent, const String& title)
    {
        for (auto* child : parent.getChildren()) {
            if (auto* slider = dynamic_cast<Slider*> (child); slider != nullptr && slider->getTitle() == title)
                return slider;
            if (auto* found = sliderTitled (*child, title))
                return found;
        }
        return nullptr;
    }

    /// As an arrow key: the value, with no drag around it.
    void changeByKey (Slider& slider, double value)
    {
        slider.setValue (value, sendNotificationSync);
    }

    int numUndoSteps (UndoManager& undo)
    {
        return undo.getUndoDescriptions().size();
    }
}

SCENARIO ("a send knob moved by key makes the send, one undo step a key", "[interface][accessibility][values]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto track = engine.track (0);
    REQUIRE (track != nullptr);
    auto aux = engine->getAudioTrackContainer()->addAuxBus ("Reverb");
    REQUIRE (aux != nullptr);
    auto& undo = *engine->getUndoManager();
    auto channel = track->getChannel (0);
    REQUIRE (channel != nullptr);

    {
        SendKnobComponent knob (MixerContext { engine.ptr(), {}, {} }, track->getId(), 0, aux->getId(), "Reverb");
        auto* dial = sliderTitled (knob, "Send to Reverb");
        REQUIRE (dial != nullptr);
        REQUIRE (channel->sends.get (aux->getId()) == nullptr);

        const auto stepsBefore = numUndoSteps (undo);

        GIVEN ("the knob turned up by key")
        {
            changeByKey (*dial, -12.0);

            THEN ("the send is there, at that level, as one step")
            {
                auto send = channel->sends.get (aux->getId());
                REQUIRE (send != nullptr);
                REQUIRE_THAT (send->level.load(), WithinAbs (Decibels::decibelsToGain (-12.0f), 1.0e-4));
                REQUIRE (numUndoSteps (undo) == stepsBefore + 1);
                REQUIRE (undo.getUndoDescription() == "Set Send");

                AND_THEN ("undo takes the send away again")
                {
                    REQUIRE (undo.undo());
                    REQUIRE (channel->sends.get (aux->getId()) == nullptr);
                }
            }

            WHEN ("a second key follows")
            {
                changeByKey (*dial, -6.0);

                THEN ("that is a step of its own")
                {
                    REQUIRE_THAT (channel->sends.get (aux->getId())->level.load(), WithinAbs (Decibels::decibelsToGain (-6.0f), 1.0e-4));
                    REQUIRE (numUndoSteps (undo) == stepsBefore + 2);
                }
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

SCENARIO ("a position number stepped by key moves the play position by one unit", "[interface][accessibility][values]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto scheduler = engine->getPlayListScheduler();

    {
        HeaderComponent header (engine.ptr());
        auto* bars = sliderTitled (header, "Position, bar");
        auto* beats = sliderTitled (header, "Position, beat");
        REQUIRE (bars != nullptr);
        REQUIRE (beats != nullptr);

        GIVEN ("the position at the third bar, shown by the header's timer")
        {
            const auto thirdBar = audium::TempoProvider::barsToClocks (2.0);
            scheduler->setAbsoluteStartPosition (thirdBar, audium::clocks);
            header.timerCallback();
            REQUIRE (bars->getValue() == 2.0);

            WHEN ("the bar is stepped up by key")
            {
                changeByKey (*bars, bars->getValue() + 1.0);

                THEN ("the position is one bar on, not the whole number of bars")
                {
                    REQUIRE_THAT (scheduler->getAbsoluteStartPosition (audium::clocks),
                                  WithinAbs (audium::TempoProvider::barsToClocks (3.0), 1.0e-6));
                }
            }

            WHEN ("the beat is stepped up by key")
            {
                changeByKey (*beats, beats->getValue() + 1.0);

                THEN ("the position is one beat on")
                {
                    REQUIRE_THAT (scheduler->getAbsoluteStartPosition (audium::clocks),
                                  WithinAbs (thirdBar + audium::TempoProvider::beatsToClocks (1.0), 1.0e-6));
                }
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

namespace
{
    /// Rows of their own heights, as the track and channel lists have.
    struct MixedHeightRows final : audium::ListBoxModel
    {
        std::vector<int> heights { 100, 20, 20, 200, 20, 20 };

        int getNumRows() override { return static_cast<int> (heights.size()); }
        int getRowHeight (int row) const override { return heights[static_cast<size_t> (row)]; }
        void paintListBoxItem (int, Graphics&, int, int, bool) override {}
    };
}

SCENARIO ("a list with rows of different heights scrolls and pages by those heights", "[interface][accessibility][values][listbox]")
{
    const ScopedJuceInitialiser_GUI gui;   // the list's viewport and its timers want a message thread

    MixedHeightRows rows;
    audium::ListBox list ({}, &rows);
    list.setBounds (0, 0, 200, 150);
    list.updateContent();

    const auto topOfView = list.getRowPosition (0, true).getY();   // the first row, unscrolled

    GIVEN ("nothing scrolled")
    {
        THEN ("a row's position is the heights before it, and its height its own")
        {
            REQUIRE (list.getRowPosition (3, true).getY() == topOfView + 140);
            REQUIRE (list.getRowPosition (3, true).getHeight() == 200);
            REQUIRE (list.getRowPosition (1, true).getHeight() == 20);
        }

        WHEN ("a row inside the view is selected")
        {
            list.selectRow (1);

            THEN ("the list stays where it is")
            {
                REQUIRE (list.getRowPosition (0, true).getY() == topOfView);
            }
        }

        WHEN ("a row below the view, taller than the view, is selected")
        {
            list.selectRow (3);

            THEN ("its top is at the top of the view")
            {
                REQUIRE (list.getRowPosition (3, true).getY() == topOfView);
            }

            AND_WHEN ("a row above the view is selected")
            {
                list.selectRow (1);

                THEN ("the list scrolls up to it, no further")
                {
                    REQUIRE (list.getRowPosition (1, true).getY() == topOfView);
                }

                AND_WHEN ("the row after it, in the view, is selected")
                {
                    list.selectRow (2);

                    THEN ("the list stays where it is")
                    {
                        REQUIRE (list.getRowPosition (1, true).getY() == topOfView);
                    }
                }
            }
        }

        WHEN ("the last row is selected")
        {
            list.selectRow (5);

            THEN ("its bottom is at the bottom of the view")
            {
                const auto row = list.getRowPosition (5, true);
                REQUIRE (row.getBottom() == topOfView + 150);
            }
        }
    }

    GIVEN ("the first row selected")
    {
        list.selectRow (0);

        WHEN ("Page Down is pressed")
        {
            REQUIRE (list.keyPressed (KeyPress (KeyPress::pageDownKey)));

            THEN ("the selection moves on by the rows that fit a view: the two small ones, not the tall one")
            {
                REQUIRE (list.getSelectedRow() == 2);
            }

            AND_WHEN ("Page Down is pressed again")
            {
                REQUIRE (list.keyPressed (KeyPress (KeyPress::pageDownKey)));

                THEN ("a row taller than the view is still one step")
                {
                    REQUIRE (list.getSelectedRow() == 3);
                }

                AND_WHEN ("Page Up is pressed")
                {
                    REQUIRE (list.keyPressed (KeyPress (KeyPress::pageUpKey)));

                    THEN ("the selection moves back over the rows that fit a view")
                    {
                        REQUIRE (list.getSelectedRow() == 0);
                    }
                }
            }
        }
    }
}
