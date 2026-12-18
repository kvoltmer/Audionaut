//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <JuceHeader.h>

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Interface/Components/HeaderPanel/HeaderComponent.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"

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

        // The dragged value runs on (3, 4, 5) while the number shown starts again at the bar line: the timer
        // must not take the shown number as where the drag counts from.
        GIVEN ("the position at the fourth beat of the first bar, shown by the header's timer")
        {
            scheduler->setAbsoluteStartPosition (audium::TempoProvider::beatsToClocks (3.0), audium::clocks);
            header.timerCallback();
            REQUIRE (beats->getValue() == 3.0);

            WHEN ("the beat is dragged up two steps, the timer showing the position in between")
            {
                beats->onDragStart();
                beats->setValue (4.0, sendNotificationSync);
                header.timerCallback();
                REQUIRE (bars->getValue() == 1.0);
                REQUIRE (beats->getValue() == 0.0);
                beats->setValue (5.0, sendNotificationSync);
                beats->onDragEnd();

                THEN ("the position is two beats on, in the second bar")
                {
                    REQUIRE_THAT (scheduler->getAbsoluteStartPosition (audium::clocks),
                                  WithinAbs (audium::TempoProvider::beatsToClocks (5.0), 1.0e-6));
                }

                AND_WHEN ("the beat is then stepped up by key")
                {
                    header.timerCallback();
                    changeByKey (*beats, beats->getValue() + 1.0);

                    THEN ("the position is one beat on")
                    {
                        REQUIRE_THAT (scheduler->getAbsoluteStartPosition (audium::clocks),
                                      WithinAbs (audium::TempoProvider::beatsToClocks (6.0), 1.0e-6));
                    }
                }
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}
