//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <JuceHeader.h>

#include "Application/AltKeyTap.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Engine/Region/AudioRegion.h"
#include "Interface/Accessibility/AccessibleControls.h"
#include "Interface/Accessibility/AccessibleTitles.h"
#include "Interface/Components/HeaderPanel/HeaderComponent.h"
#include "Interface/Components/MiddlePanel/ChannelView/ChannelComponent.h"
#include "Interface/Components/MixerPanel/MixerContext.h"
#include "Interface/Components/MixerPanel/MixerSectionBar.h"
#include "Interface/Components/MixerPanel/MixerStripComponent.h"
#include "Interface/Controls/LevelMeter.h"
#include "Interface/Controls/LoadMeter.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Interface/Models/PlayListRows.h"
#include "Interface/Models/RowNames.h"
#include "Interface/Models/TrackListBoxModels.h"

#include "TestEngine.h"

using namespace juce;

namespace {

/** What a screen reader says for a control: the handler's title. The handler
    is made directly - getAccessibilityHandler() gives none without a window. */
String spokenTitle (Component& component)
{
    auto handler = component.createAccessibilityHandler();
    return handler != nullptr ? handler->getTitle() : String();
}

/** The sliders, combo boxes, text fields and buttons below a component: the
    controls a screen reader lands on and that say nothing without a title. */
void collectControls (Component& parent, std::vector<Component*>& controls)
{
    for (auto* child : parent.getChildren()) {
        if (dynamic_cast<Slider*> (child) != nullptr
            || dynamic_cast<ComboBox*> (child) != nullptr
            || dynamic_cast<TextEditor*> (child) != nullptr
            || dynamic_cast<Button*> (child) != nullptr) {
            controls.push_back (child);
            continue;   // a slider's own text box and buttons are its parts
        }

        collectControls (*child, controls);
    }
}

ModifierKeys keys (int flags) { return ModifierKeys (flags); }

/** Every component below @p parent that a screen reader is told of as a
    button, by the name it says: the controls Audionaut paints itself among them. */
void collectButtonTitles (Component& parent, StringArray& titles)
{
    for (auto* child : parent.getChildren()) {
        if (! child->isAccessible())
            continue;

        if (auto handler = child->createAccessibilityHandler(); handler != nullptr && handler->getRole() == AccessibilityRole::button)
            titles.add (handler->getTitle());

        collectButtonTitles (*child, titles);
    }
}

} // namespace

// A tap of Alt opens the menu bar on Windows and Linux. Alt is also the
// modifier that copies a dragged clip, so only a press and release with
// nothing in between counts.
SCENARIO ("a tap of the Alt key is told from Alt as a modifier", "[interface][accessibility][keyboard]")
{
    audium::AltKeyTap tap;
    const auto alt = ModifierKeys::altModifier;

    GIVEN ("Alt pressed alone")
    {
        REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));

        THEN ("releasing it is a tap")
        {
            REQUIRE (tap.modifiersChanged (keys (0)));
        }

        THEN ("the key repeating while held changes nothing")
        {
            REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
            REQUIRE (tap.modifiersChanged (keys (0)));
        }

        WHEN ("a key is pressed while it is held")
        {
            tap.otherInput();

            THEN ("releasing it is no tap, also not after a repeat")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
                REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
            }
        }

        WHEN ("a mouse button goes down while it is held, as in a copy drag")
        {
            REQUIRE_FALSE (tap.modifiersChanged (keys (alt | ModifierKeys::leftButtonModifier)));

            THEN ("releasing the button and then Alt is no tap")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
                REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
            }
        }

        WHEN ("Shift joins it")
        {
            REQUIRE_FALSE (tap.modifiersChanged (keys (alt | ModifierKeys::shiftModifier)));

            THEN ("releasing both is no tap, in either order")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (ModifierKeys::shiftModifier)));
                REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
            }
        }

        WHEN ("it was tapped once")
        {
            REQUIRE (tap.modifiersChanged (keys (0)));

            THEN ("the next tap counts again")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
                REQUIRE (tap.modifiersChanged (keys (0)));
            }
        }
    }

    GIVEN ("Alt pressed while Ctrl is already held")
    {
        REQUIRE_FALSE (tap.modifiersChanged (keys (ModifierKeys::ctrlModifier)));
        REQUIRE_FALSE (tap.modifiersChanged (keys (ModifierKeys::ctrlModifier | alt)));

        THEN ("releasing Ctrl first and Alt after it is no tap")
        {
            REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
            REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
        }
    }

    GIVEN ("Alt pressed, and a key that the focused control used")
    {
        REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
        tap.otherInput();

        THEN ("releasing Alt is no tap")
        {
            REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
        }
    }

    GIVEN ("Alt pressed, and the window left with Alt+Tab")
    {
        REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
        tap.focusChanged (true);    // the focus is gone, Alt still down

        WHEN ("the window is back with Alt still held")
        {
            tap.focusChanged (true);
            REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));

            THEN ("releasing Alt is no tap")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
            }
        }

        WHEN ("the window is back after Alt was let go")
        {
            tap.focusChanged (false);

            THEN ("the release that still arrives is no tap")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (0)));
            }

            THEN ("the next tap counts")
            {
                REQUIRE_FALSE (tap.modifiersChanged (keys (alt)));
                REQUIRE (tap.modifiersChanged (keys (0)));
            }
        }
    }
}

// Every list said "Row 1", "Row 2": the models now name the track, channel,
// region or clip a row shows.
SCENARIO ("list rows are named by what they show", "[interface][accessibility][rows]")
{
    TestEngine engine;

    auto inFile = File (String (CURRENT_SOURCE_DIR) + String ("/TestFiles/120-funk-1-sec.wav"));
    REQUIRE (inFile.existsAsFile());

    GIVEN ("a track called Drums with one clip, one second in")
    {
        engine->getProjectSerializer()->createNewProject();
        auto track = engine.track (0);
        REQUIRE (track != nullptr);
        track->setAudioTrackName ("Drums");
        REQUIRE (track->addAudioFiles ({ inFile.getFullPathName() }, 0.0, nullptr, false));

        auto playList = track->getPlayListContainer();
        auto clip = playList->getPlayListItem (0);
        REQUIRE (clip != nullptr);
        auto region = clip->getRegion();
        clip->setAbsolutePosition (1.0, audium::seconds);

        THEN ("a track row is the track's name")
        {
            TrackRowsListBoxModel model (engine.ptr());
            REQUIRE (model.getNameForRow (0) == "Drums");
            REQUIRE (model.getNameForRow (99).isEmpty());
        }

        THEN ("a channel row names the track and counts the channel from one")
        {
            REQUIRE (audium::rowNames::forChannel (*track, 0) == "Drums, channel 1");
            REQUIRE (audium::rowNames::forChannel (*track, 1) == "Drums, channel 2");
        }

        THEN ("a region row gives name, start and length")
        {
            const auto name = audium::rowNames::forRegion (*region);
            REQUIRE (name.startsWith (region->getName() + ", start 0.00 seconds, length "));
            REQUIRE (name.endsWith (" seconds"));
        }

        THEN ("the play list rows are the gap and the clip behind it")
        {
            const auto rows = audium::buildPlayListRows (*playList);
            REQUIRE (rows.size() == 2);

            REQUIRE (audium::rowNames::forPlayListRow (*playList, rows[0]) == "Gap before " + region->getName());

            const auto clipName = audium::rowNames::forPlayListRow (*playList, rows[1]);
            REQUIRE (clipName.startsWith (region->getName() + ", at 1.00 seconds, length "));
        }

        THEN ("a row there is no clip for has no name")
        {
            REQUIRE (audium::rowNames::forPlayListRow (*playList, { 7, false }).isEmpty());
        }
    }
}

// A slider, a combo box and a text field say nothing without a title, and
// the channel keys said "S", "M" and "I".
SCENARIO ("the controls of the header and of a channel have spoken names", "[interface][accessibility][titles]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto track = engine.track (0);
    REQUIRE (track != nullptr);
    track->setAudioTrackName ("Drums");

    GIVEN ("the header")
    {
        HeaderComponent header (engine.ptr());

        std::vector<Component*> controls;
        collectControls (header, controls);
        REQUIRE (controls.size() >= 9);   // link, tempo, three position numbers, play, stop, record, loop

        THEN ("no control is silent")
        {
            for (auto* control : controls) {
                INFO ("control: " << control->getName());
                REQUIRE (spokenTitle (*control).isNotEmpty());
            }
        }

        THEN ("the position numbers say what they count")
        {
            StringArray titles;
            for (auto* control : controls)
                titles.add (spokenTitle (*control));

            REQUIRE (titles.contains ("Tempo"));
            REQUIRE (titles.contains ("Position, bar"));
            REQUIRE (titles.contains ("Position, beat"));
            REQUIRE (titles.contains ("Position, sixteenth"));
        }
    }

    GIVEN ("the strip of the track's second channel")
    {
        ChannelComponent strip (track, engine.ptr(), 1);

        std::vector<Component*> controls;
        collectControls (strip, controls);

        StringArray titles;
        for (auto* control : controls)
            titles.add (spokenTitle (*control));

        THEN ("the keys say what they do, and for which channel")
        {
            REQUIRE (titles.contains ("Record enable, Drums, channel 2"));
            REQUIRE (titles.contains ("Input monitor, Drums, channel 2"));
            REQUIRE (titles.contains ("Solo, Drums, channel 2"));
            REQUIRE (titles.contains ("Mute, Drums, channel 2"));
        }

        WHEN ("the track is renamed and the strip re-reads it for another row")
        {
            track->setAudioTrackName ("Bass");
            strip.refreshComponent (track, 0, false);

            THEN ("the keys follow")
            {
                titles.clear();
                for (auto* control : controls)
                    titles.add (spokenTitle (*control));

                REQUIRE (titles.contains ("Solo, Bass, channel 1"));
                REQUIRE_FALSE (titles.contains ("Solo, Drums, channel 2"));
            }
        }
    }

    GIVEN ("the mixer strip of the track's first channel")
    {
        MixerStripComponent strip (MixerContext { engine.ptr(), {}, {} }, track, 0);

        std::vector<Component*> controls;
        collectControls (strip, controls);

        StringArray titles;
        for (auto* control : controls)
            titles.add (spokenTitle (*control));

        THEN ("the keys, the pan and the fader say what they do, and for which channel")
        {
            REQUIRE (titles.contains ("Record enable, Drums, channel 1"));
            REQUIRE (titles.contains ("Input monitor, Drums, channel 1"));
            REQUIRE (titles.contains ("Solo, Drums, channel 1"));
            REQUIRE (titles.contains ("Mute, Drums, channel 1"));
            REQUIRE (titles.contains ("Pan, Drums, channel 1"));
            REQUIRE (titles.contains ("Volume, Drums, channel 1"));
        }

        THEN ("no slider or key of the strip is silent")
        {
            for (auto* control : controls) {
                INFO ("control: " << control->getName());
                REQUIRE (spokenTitle (*control).isNotEmpty());
            }
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

// Space used to play only, while the Play button also started the take when
// recording was armed: nothing could be recorded from the keyboard.
SCENARIO ("starting the transport records when recording is armed", "[engine][accessibility][recording]")
{
    TestEngine engine;

    engine->getProjectSerializer()->createNewProject (1);
    auto scheduler = engine->getPlayListScheduler();
    auto track = engine.track (0);
    REQUIRE (track != nullptr);

    scheduler->prepareToPlay (512, 44100.0);
    scheduler->setAbsoluteStartPosition (0.0, audium::seconds);

    auto undo = engine->getUndoManager();

    GIVEN ("a record-enabled channel and recording armed")
    {
        track->setRecordEnabled (0, true);
        scheduler->armRecording (true);
        REQUIRE (scheduler->isRecordingArmed());
        REQUIRE_FALSE (track->isRecording (0));   // armed while stopped: nothing runs yet

        WHEN ("the transport is started")
        {
            scheduler->startPlayingOrRecording();

            // (whether it plays is the Link session's to say, and that needs a running device)
            THEN ("the take starts, as one undo step")
            {
                REQUIRE (track->isRecording (0));
                REQUIRE (undo->getUndoDescription() == "Record");
            }

            scheduler->stopPlaying();
        }
    }

    GIVEN ("a record-enabled channel, recording not armed")
    {
        track->setRecordEnabled (0, true);
        const auto stepBefore = undo->getUndoDescription();

        WHEN ("the transport is started")
        {
            scheduler->startPlayingOrRecording();

            THEN ("no take starts and no step is recorded")
            {
                REQUIRE_FALSE (track->isRecording (0));
                REQUIRE (undo->getUndoDescription() == stepBefore);
            }

            scheduler->stopPlaying();
        }
    }
}

// The record keys are buttons the keyboard cannot reach yet: a command arms
// every channel of the selected tracks, and disarms them again.
SCENARIO ("the selected tracks are record-enabled from the keyboard", "[interface][accessibility][recording]")
{
    TestEngine engine;

    engine->getProjectSerializer()->createNewProject();
    auto first = engine.track (0);
    REQUIRE (first != nullptr);

    GIVEN ("no track selected")
    {
        first->setSelected (false);

        WHEN ("the command runs")
        {
            ChannelActions::toggleRecordEnabledOfSelectedTracks (engine.ptr());

            THEN ("nothing is armed")
            {
                REQUIRE_FALSE (first->isRecordEnabled());
            }
        }
    }

    GIVEN ("two selected tracks of two channels, with an input for the first channel only")
    {
        auto second = engine.tracks()->createNewAudioTrack ("Second");
        REQUIRE (second != nullptr);
        first->ensureNumChannels (2);
        second->ensureNumChannels (2);
        first->setSelected (true);
        second->setSelected (true);

        const auto firstChannelOnly = [] (const std::shared_ptr<audium::AudioTrack>&, int channel) { return channel == 0; };
        auto undoManager = engine.tracks()->getUndoManager();
        undoManager->clearUndoHistory();

        WHEN ("the command runs")
        {
            ChannelActions::toggleRecordEnabledOfSelectedTracks (engine.ptr(), firstChannelOnly);

            THEN ("the channels with an input are armed and the others are not")
            {
                REQUIRE (first->isRecordEnabled (0));
                REQUIRE_FALSE (first->isRecordEnabled (1));
                REQUIRE (second->isRecordEnabled (0));
                REQUIRE_FALSE (second->isRecordEnabled (1));
            }

            THEN ("one undo disarms both tracks")
            {
                REQUIRE (undoManager->undo());
                REQUIRE_FALSE (undoManager->canUndo());

                for (auto& track : engine.tracks()->getAudioTracks())
                    REQUIRE_FALSE (track->isRecordEnabled());
            }

            AND_WHEN ("it runs again")
            {
                ChannelActions::toggleRecordEnabledOfSelectedTracks (engine.ptr(), firstChannelOnly);

                THEN ("both tracks are disarmed")
                {
                    REQUIRE_FALSE (first->isRecordEnabled());
                    REQUIRE_FALSE (second->isRecordEnabled());
                }
            }
        }
    }
}

// A component that paints a name and takes a click is an unnamed group to a
// screen reader until it hands out one of these.
SCENARIO ("a painted control is a button with a name to a screen reader", "[interface][accessibility][controls]")
{
    GIVEN ("a component with the button handler, named by a callback")
    {
        struct Painted : public Component
        {
            std::unique_ptr<AccessibilityHandler> createAccessibilityHandler() override
            {
                return audium::accessibleControls::makeButton (*this, { [this] { return name; },
                                                                        [this] { ++presses; },
                                                                        [this] { ++menus; },
                                                                        [] { return String ("What it does"); },
                                                                        [this] { return selected; } });
            }

            String name { "Drums" };
            int presses = 0, menus = 0;
            bool selected = false;
        };

        Painted painted;
        auto handler = painted.createAccessibilityHandler();
        REQUIRE (handler != nullptr);

        THEN ("it is a button with the name and the help")
        {
            REQUIRE (handler->getRole() == AccessibilityRole::button);
            REQUIRE (handler->getTitle() == "Drums");
            REQUIRE (handler->getHelp() == "What it does");
        }

        THEN ("the name follows a rename without a new handler")
        {
            painted.name = "Bass";
            REQUIRE (handler->getTitle() == "Bass");
        }

        THEN ("a press and the menu reach the component")
        {
            REQUIRE (handler->getActions().invoke (AccessibilityActionType::press));
            REQUIRE (handler->getActions().invoke (AccessibilityActionType::showMenu));
            REQUIRE (painted.presses == 1);
            REQUIRE (painted.menus == 1);
        }

        THEN ("it says whether it is selected")
        {
            REQUIRE (handler->getCurrentState().isSelectable());
            REQUIRE_FALSE (handler->getCurrentState().isSelected());

            painted.selected = true;
            REQUIRE (handler->getCurrentState().isSelected());
        }
    }

    GIVEN ("a component with the text handler")
    {
        Component painted;
        auto handler = audium::accessibleControls::makeText (painted, [] { return String ("Gap before Take 1"); });

        THEN ("it is a text with that name")
        {
            REQUIRE (handler->getRole() == AccessibilityRole::staticText);
            REQUIRE (handler->getTitle() == "Gap before Take 1");
        }
    }
}

SCENARIO ("meters: a level says nothing, a load can be asked for", "[interface][accessibility][controls]")
{
    GIVEN ("a level meter and a stereo meter")
    {
        LevelMeter level (true, false);
        StereoMeter stereo;

        THEN ("a screen reader is not told of them")
        {
            REQUIRE_FALSE (level.isAccessible());
            REQUIRE_FALSE (stereo.isAccessible());
        }
    }

    GIVEN ("a load meter")
    {
        LoadMeter meter;
        meter.setFallsInstantly (true);
        auto handler = meter.createAccessibilityHandler();
        REQUIRE (handler != nullptr);

        THEN ("it is a value under a name of its own")
        {
            REQUIRE (handler->getRole() == AccessibilityRole::progressBar);
            REQUIRE (handler->getTitle() == "Audio processing load");
            REQUIRE (handler->getValueInterface() != nullptr);
            REQUIRE (handler->getValueInterface()->isReadOnly());
            REQUIRE (handler->getValueInterface()->getCurrentValueAsString() == "0 %");
        }

        THEN ("a title given to it is the name")
        {
            meter.setTitle ("Load of thread 2");
            REQUIRE (handler->getTitle() == "Load of thread 2");
        }
    }
}

SCENARIO ("the painted parts of a mixer strip have spoken names", "[interface][accessibility][controls]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto track = engine.track (0);
    REQUIRE (track != nullptr);
    track->setAudioTrackName ("Drums");

    GIVEN ("the mixer strip of the track's first channel")
    {
        MixerStripComponent strip (MixerContext { engine.ptr(), {}, {} }, track, 0);

        StringArray titles;
        collectButtonTitles (strip, titles);

        THEN ("the name bar is a button named by track and channel")
        {
            REQUIRE (titles.contains ("Drums, channel 1"));
        }

        THEN ("the level readout says what its number is")
        {
            auto found = false;
            for (auto& title : titles)
                found = found || title.startsWith ("Volume, Drums, channel 1: ");

            REQUIRE (found);
        }
    }

    GIVEN ("the I/O rows of that channel")
    {
        StripIo io (StripChannel { MixerContext { engine.ptr(), {}, {} }, track, 0 });
        io.refresh();

        StringArray titles;
        collectButtonTitles (io, titles);

        THEN ("input and output are buttons that say which route they are, and whose")
        {
            REQUIRE (titles.size() == 2);
            REQUIRE (titles[0].startsWith ("Input, Drums, channel 1: "));
            REQUIRE (titles[1].startsWith ("Output, Drums, channel 1: "));
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

// The bar's toggles paint a glyph each. Named by their section alone they read
// like the strips' own controls ("Pan"), and said nothing of being on or off.
SCENARIO ("the mixer's section toggles say what they show and whether it is shown", "[interface][accessibility][controls]")
{
    GIVEN ("the bar at the mixer's left edge, every section shown")
    {
        MixerSectionBar bar;
        int changedTo = -1;
        bar.onChange = [&changedTo] (int sections) { changedTo = sections; };

        const StringArray expected { "Show input and output", "Show inserts", "Show sends", "Show pan",
                                     "Show record, monitor, solo and mute" };
        REQUIRE (bar.getNumChildComponents() == expected.size());

        THEN ("each toggle is named by what it shows, and is on")
        {
            for (int i = 0; i < expected.size(); ++i) {
                auto handler = bar.getChildComponent (i)->createAccessibilityHandler();
                REQUIRE (handler != nullptr);
                REQUIRE (handler->getTitle() == expected[i]);
                REQUIRE (handler->getCurrentState().isCheckable());
                REQUIRE (handler->getCurrentState().isChecked());
            }
        }

        WHEN ("a screen reader toggles the pan section")
        {
            auto handler = bar.getChildComponent (3)->createAccessibilityHandler();
            REQUIRE (handler->getActions().invoke (AccessibilityActionType::toggle));

            THEN ("the section is hidden, the owner is told, and the toggle is off")
            {
                REQUIRE (changedTo == (MixerLayout::allSections & ~MixerLayout::Section::pan));
                REQUIRE (bar.getSections() == changedTo);
                REQUIRE_FALSE (handler->getCurrentState().isChecked());
            }

            AND_WHEN ("it is pressed")
            {
                REQUIRE (handler->getActions().invoke (AccessibilityActionType::press));
                MessageManager::getInstance()->runDispatchLoopUntil (50);

                THEN ("the section is shown again")
                {
                    REQUIRE (bar.getSections() == MixerLayout::allSections);
                    REQUIRE (handler->getCurrentState().isChecked());
                }
            }
        }
    }
}
