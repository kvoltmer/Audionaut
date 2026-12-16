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
#include "Interface/Components/MixerPanel/MixerBusStripComponent.h"
#include "Interface/Components/MixerPanel/MixerContext.h"
#include "Interface/Components/MixerPanel/MixerStripComponent.h"
#include "Interface/Components/MixerPanel/SendKnobComponent.h"
#include "Interface/Controls/UndoableSliderEdit.h"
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

SCENARIO ("a slider's change without a drag is bracketed as a drag is", "[interface][accessibility][values]")
{
    const ScopedJuceInitialiser_GUI gui;   // the edit's pause is a timer

    Slider slider;
    slider.setRange (0.0, 10.0, 1.0);
    audium::UndoableSliderEdit edit;
    int begun = 0, changed = 0, ended = 0;
    edit.attach (slider, { [&] { ++begun; }, [&] { ++changed; }, [&] { ++ended; } });

    GIVEN ("three changes by key")
    {
        changeByKey (slider, 1.0);
        changeByKey (slider, 2.0);
        changeByKey (slider, 3.0);

        THEN ("the edit began once, took each value, and is still open")
        {
            REQUIRE (begun == 1);
            REQUIRE (changed == 3);
            REQUIRE (ended == 0);
            REQUIRE (edit.isOpen());
            REQUIRE (audium::UndoableSliderEdit::anyOpen());
        }

        WHEN ("the open edits are closed, as before an undo")
        {
            audium::UndoableSliderEdit::finishAll();

            THEN ("it ended once")
            {
                REQUIRE (ended == 1);
                REQUIRE_FALSE (edit.isOpen());
                REQUIRE_FALSE (audium::UndoableSliderEdit::anyOpen());
            }

            AND_WHEN ("a key changes the value again")
            {
                changeByKey (slider, 4.0);

                THEN ("that is a second edit")
                {
                    REQUIRE (begun == 2);
                    edit.finish();
                    REQUIRE (ended == 2);
                }
            }
        }

        WHEN ("a drag starts on the same slider")
        {
            {
                Slider::ScopedDragNotification drag (slider);
                slider.setValue (7.0, sendNotificationSync);
            }

            THEN ("the keys' edit ended first, and the drag is an edit of its own")
            {
                REQUIRE (begun == 2);
                REQUIRE (ended == 2);
                REQUIRE_FALSE (edit.isOpen());
            }
        }

        WHEN ("another slider is changed")
        {
            Slider other;
            other.setRange (0.0, 10.0, 1.0);
            audium::UndoableSliderEdit otherEdit;
            int otherBegun = 0, endedWhenOtherBegan = -1;
            otherEdit.attach (other, { [&] { ++otherBegun; endedWhenOtherBegan = ended; }, {}, {} });
            changeByKey (other, 5.0);

            THEN ("the first slider's edit ended before the other's began")
            {
                REQUIRE (otherBegun == 1);
                REQUIRE (endedWhenOtherBegan == 1);
                REQUIRE (otherEdit.isOpen());
            }
        }
    }

    GIVEN ("a change the owner makes as one step")
    {
        edit.asOneStep ([&] { slider.setValue (6.0, sendNotificationSync); });

        THEN ("it began, changed and ended at once")
        {
            REQUIRE (begun == 1);
            REQUIRE (changed == 1);
            REQUIRE (ended == 1);
            REQUIRE_FALSE (edit.isOpen());
        }
    }

    GIVEN ("an edit open when its owner goes")
    {
        {
            Slider shortLived;
            shortLived.setRange (0.0, 10.0, 1.0);
            audium::UndoableSliderEdit shortLivedEdit;
            shortLivedEdit.attach (shortLived, { {}, {}, [&] { ++ended; } });
            changeByKey (shortLived, 2.0);
            REQUIRE (ended == 0);
        }

        THEN ("it ended with the owner")
        {
            REQUIRE (ended == 1);
            REQUIRE_FALSE (audium::UndoableSliderEdit::anyOpen());
        }
    }
}

SCENARIO ("a mixer strip's fader and pan moved by key are one undo step each", "[interface][accessibility][values]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto track = engine.track (0);
    REQUIRE (track != nullptr);
    track->setAudioTrackName ("Drums");
    auto& undo = *engine->getUndoManager();

    {
        MixerStripComponent strip (MixerContext { engine.ptr(), {}, {} }, track, 0);
        auto* fader = sliderTitled (strip, "Volume, Drums, channel 1");
        auto* pan = sliderTitled (strip, "Pan, Drums, channel 1");
        REQUIRE (fader != nullptr);
        REQUIRE (pan != nullptr);

        const auto stepsBefore = numUndoSteps (undo);
        const auto gainBefore = track->getGain (0);
        const auto panBefore = track->getPan (0);

        GIVEN ("the fader stepped down three times by key")
        {
            changeByKey (*fader, -1.0);
            changeByKey (*fader, -2.0);
            changeByKey (*fader, -3.0);

            THEN ("the channel has the level at once")
            {
                REQUIRE_THAT (track->getGain (0), WithinAbs (Decibels::decibelsToGain (-3.0f), 1.0e-4));
            }

            WHEN ("the keys have rested")
            {
                audium::UndoableSliderEdit::finishAll();

                THEN ("that is one undo step, and undo goes back to the level before the first key")
                {
                    REQUIRE (numUndoSteps (undo) == stepsBefore + 1);
                    REQUIRE (undo.getUndoDescription() == "Set Gain");
                    REQUIRE (undo.undo());
                    REQUIRE_THAT (track->getGain (0), WithinAbs (gainBefore, 1.0e-6));
                }
            }

            WHEN ("the pan is moved by key before the fader's keys have rested")
            {
                changeByKey (*pan, 0.5);
                audium::UndoableSliderEdit::finishAll();

                THEN ("both are steps: the track's one bracket did not lose the fader's")
                {
                    REQUIRE (numUndoSteps (undo) == stepsBefore + 2);
                    REQUIRE (undo.getUndoDescription() == "Set Pan");
                    REQUIRE (undo.undo());
                    REQUIRE_THAT (track->getPan (0), WithinAbs (panBefore, 1.0e-6));
                    REQUIRE (undo.getUndoDescription() == "Set Gain");
                    REQUIRE (undo.undo());
                    REQUIRE_THAT (track->getGain (0), WithinAbs (gainBefore, 1.0e-6));
                }
            }
        }

        GIVEN ("the fader moved between a drag's start and end, as the wheel and a screen reader do")
        {
            {
                Slider::ScopedDragNotification drag (*fader);
                fader->setValue (-6.0, sendNotificationSync);
            }

            THEN ("that is one step at once")
            {
                REQUIRE_FALSE (audium::UndoableSliderEdit::anyOpen());
                REQUIRE (numUndoSteps (undo) == stepsBefore + 1);
            }
        }

        GIVEN ("a key that leaves the fader where it was")
        {
            changeByKey (*fader, fader->getValue());
            audium::UndoableSliderEdit::finishAll();

            THEN ("there is no step")
            {
                REQUIRE (numUndoSteps (undo) == stepsBefore);
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

SCENARIO ("the main strip's fader and pan moved by key are one undo step each", "[interface][accessibility][values]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto& container = *engine->getAudioTrackContainer();
    auto& undo = *engine->getUndoManager();

    {
        MixerBusStripComponent strip (MixerContext { engine.ptr(), {}, {} }, MixerBusStripComponent::masterBus);
        strip.refresh();
        auto* fader = sliderTitled (strip, "Volume, Main");
        auto* pan = sliderTitled (strip, "Pan, Main");
        REQUIRE (fader != nullptr);
        REQUIRE (pan != nullptr);

        const auto stepsBefore = numUndoSteps (undo);
        const auto gainBefore = container.getMasterGain();

        GIVEN ("the fader stepped down twice by key, then the pan moved")
        {
            changeByKey (*fader, -3.0);
            changeByKey (*fader, -6.0);
            REQUIRE_THAT (container.getMasterGain(), WithinAbs (Decibels::decibelsToGain (-6.0f), 1.0e-4));
            changeByKey (*pan, -0.5);
            audium::UndoableSliderEdit::finishAll();

            THEN ("the fader's keys are one step and the pan's another")
            {
                REQUIRE (numUndoSteps (undo) == stepsBefore + 2);
                REQUIRE (undo.getUndoDescription() == "Set Master Pan");
                REQUIRE (undo.undo());
                REQUIRE_THAT (container.getMasterPan(), WithinAbs (0.0, 1.0e-6));
                REQUIRE_THAT (container.getMasterGain(), WithinAbs (Decibels::decibelsToGain (-6.0f), 1.0e-4));
                REQUIRE (undo.undo());
                REQUIRE_THAT (container.getMasterGain(), WithinAbs (gainBefore, 1.0e-6));
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

SCENARIO ("a send knob moved by key makes the send, as one undo step", "[interface][accessibility][values]")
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

        GIVEN ("the knob turned up twice by key")
        {
            changeByKey (*dial, -12.0);
            changeByKey (*dial, -6.0);

            THEN ("the send is there, at that level")
            {
                auto send = channel->sends.get (aux->getId());
                REQUIRE (send != nullptr);
                REQUIRE_THAT (send->level.load(), WithinAbs (Decibels::decibelsToGain (-6.0f), 1.0e-4));
            }

            WHEN ("the keys have rested")
            {
                audium::UndoableSliderEdit::finishAll();

                THEN ("that is one step, and undo takes the send away again")
                {
                    REQUIRE (numUndoSteps (undo) == stepsBefore + 1);
                    REQUIRE (undo.getUndoDescription() == "Set Send");
                    REQUIRE (undo.undo());
                    REQUIRE (channel->sends.get (aux->getId()) == nullptr);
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
