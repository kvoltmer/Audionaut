//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <catch2/catch_test_macros.hpp>
#include <JuceHeader.h>

#include "Engine/Effects/AuxBus.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Project/ProjectSerializer.h"
#include "Interface/Accessibility/KeyboardFocus.h"
#include "Interface/Components/HeaderPanel/HeaderComponent.h"
#include "Interface/Components/MixerPanel/MixerContext.h"
#include "Interface/Components/MixerPanel/MixerStripComponent.h"
#include "Interface/Components/MixerPanel/SendKnobComponent.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"

#include "TestEngine.h"

using namespace juce;
using namespace audium;

// The keyboard's way through the window: panels that F6 goes between and Tab
// stays in, sliders that take Tab, and the outline of the focused control.
// There is no window here to hold a focus, so the tests ask where the focus
// would go rather than move it.

namespace
{
    /// A panel of buttons side by side, as the window's panels are for the keyboard.
    struct ButtonPanel final : Component
    {
        ButtonPanel (int order, const String& title, int numButtons)
        {
            keyboardFocus::makeFocusPanel (*this, order, title);
            setSize (300, 30);

            for (auto i = 0; i < numButtons; ++i) {
                auto* button = buttons.add (new TextButton (title + " " + String (i + 1)));
                button->setBounds (i * 60, 0, 50, 30);
                addAndMakeVisible (button);
            }
        }

        OwnedArray<TextButton> buttons;
    };

    void collectSliders (Component& parent, std::vector<Slider*>& sliders)
    {
        for (auto* child : parent.getChildren()) {
            if (auto* slider = dynamic_cast<Slider*> (child))
                sliders.push_back (slider);
            collectSliders (*child, sliders);
        }
    }

    bool contains (const std::vector<Component*>& components, const Component* wanted)
    {
        return std::find (components.begin(), components.end(), wanted) != components.end();
    }

    MouseEvent pressOn (Component& component)
    {
        return { Desktop::getInstance().getMainMouseSource(), {}, ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                 &component, &component, Time(), {}, Time(), 1, false };
    }
}

SCENARIO ("F6 goes from panel to panel, Tab stays in one", "[interface][accessibility][focus]")
{
    const ScopedJuceInitialiser_GUI gui;

    Component root;
    root.setSize (400, 300);

    // added out of order: the order is the panels' own, not the one they were added in
    ButtonPanel mixer (3, "Mixer", 2), header (1, "Transport", 3), tracks (2, "Tracks", 2);
    ButtonPanel hidden (4, "Hidden", 2), empty (5, "Empty", 0);
    Component wrapper;   // a panel may sit deeper than the root's children, as those of the middle do
    wrapper.setSize (400, 100);
    wrapper.addAndMakeVisible (mixer);
    wrapper.addAndMakeVisible (tracks);
    root.addAndMakeVisible (wrapper);
    root.addAndMakeVisible (header);
    root.addChildComponent (hidden);
    root.addAndMakeVisible (empty);

    TextButton outside ("Outside");   // in no panel
    root.addAndMakeVisible (outside);

    GIVEN ("the panels of a window")
    {
        THEN ("they are found in their order, without the hidden one and the one with nothing to focus")
        {
            const auto panels = keyboardFocus::findFocusPanels (root);
            REQUIRE (panels == std::vector<Component*> { &header, &tracks, &mixer });
        }

        THEN ("a panel is a titled keyboard focus container")
        {
            REQUIRE (header.getTitle() == "Transport");
            REQUIRE (header.isKeyboardFocusContainer());
        }

        THEN ("a control knows its panel, one outside has none")
        {
            REQUIRE (keyboardFocus::findFocusPanelOf (mixer.buttons[1]) == &mixer);
            REQUIRE (keyboardFocus::findFocusPanelOf (&outside) == nullptr);
            REQUIRE (keyboardFocus::findFocusPanelOf (nullptr) == nullptr);
        }
    }

    WHEN ("F6 is pressed with the focus in no panel")
    {
        THEN ("it goes to the first control of the first panel, backwards to the last panel's")
        {
            REQUIRE (keyboardFocus::focusPanelAfter (root, nullptr, true) == header.buttons[0]);
            REQUIRE (keyboardFocus::focusPanelAfter (root, &outside, true) == header.buttons[0]);
            REQUIRE (keyboardFocus::focusPanelAfter (root, nullptr, false) == mixer.buttons[0]);
        }
    }

    WHEN ("F6 is pressed with the focus in a panel")
    {
        THEN ("it goes to the next panel's first control, and around at the end")
        {
            REQUIRE (keyboardFocus::focusPanelAfter (root, header.buttons[2], true) == tracks.buttons[0]);
            REQUIRE (keyboardFocus::focusPanelAfter (root, tracks.buttons[0], true) == mixer.buttons[0]);
            REQUIRE (keyboardFocus::focusPanelAfter (root, mixer.buttons[1], true) == header.buttons[0]);
        }

        THEN ("Shift+F6 goes the other way")
        {
            REQUIRE (keyboardFocus::focusPanelAfter (root, tracks.buttons[1], false) == header.buttons[0]);
            REQUIRE (keyboardFocus::focusPanelAfter (root, header.buttons[0], false) == mixer.buttons[0]);
        }
    }

    WHEN ("Tab is pressed in a panel")
    {
        KeyboardFocusTraverser traverser;

        THEN ("it walks that panel's controls and no other's")
        {
            REQUIRE (traverser.getNextComponent (header.buttons[0]) == header.buttons[1]);
            REQUIRE (traverser.getNextComponent (header.buttons[1]) == header.buttons[2]);
            REQUIRE (traverser.getNextComponent (header.buttons[2]) == nullptr);   // the end: JUCE wraps to the panel's first

            const auto controls = traverser.getAllComponents (&header);
            REQUIRE (controls.size() == 3);
            REQUIRE_FALSE (contains (controls, tracks.buttons[0]));
        }
    }

    WHEN ("there is no panel")
    {
        Component bare;
        TextButton button;
        bare.addAndMakeVisible (button);

        THEN ("F6 has nowhere to go")
        {
            REQUIRE (keyboardFocus::focusPanelAfter (bare, &button, true) == nullptr);
        }
    }
}

SCENARIO ("the header and the mixer's sliders are reached with Tab, a send knob is not", "[interface][accessibility][focus]")
{
    TestEngine engine;
    AudiumLookAndFeel lookAndFeel;
    LookAndFeel::setDefaultLookAndFeel (&lookAndFeel);

    engine->getProjectSerializer()->createNewProject();
    auto track = engine.track (0);
    REQUIRE (track != nullptr);

    GIVEN ("the header")
    {
        HeaderComponent header (engine.ptr());

        std::vector<Slider*> sliders;
        collectSliders (header, sliders);
        REQUIRE (sliders.size() == 4);   // tempo, bar, beat, sixteenth

        THEN ("it is the Transport panel, the first of the window")
        {
            Component root;
            root.addAndMakeVisible (header);

            REQUIRE (header.getTitle() == "Transport");
            REQUIRE (keyboardFocus::findFocusPanels (root) == std::vector<Component*> { &header });
            REQUIRE (keyboardFocus::findFocusPanelOf (sliders.front()) == &header);
        }

        THEN ("each of its sliders is in the Tab order, and takes no focus from a click")
        {
            const auto controls = KeyboardFocusTraverser().getAllComponents (&header);

            for (auto* slider : sliders) {
                INFO ("slider: " << slider->getTitle());
                REQUIRE (slider->getWantsKeyboardFocus());
                REQUIRE_FALSE (slider->getMouseClickGrabsKeyboardFocus());
                REQUIRE (contains (controls, slider));
            }
        }
    }

    GIVEN ("a mixer strip")
    {
        MixerStripComponent strip (MixerContext { engine.ptr(), {}, {} }, track, 0);

        std::vector<Slider*> sliders;
        collectSliders (strip, sliders);

        THEN ("its pan and its fader take Tab")
        {
            auto reachable = 0;
            for (auto* slider : sliders) {
                if (slider->getTitle().startsWith ("Pan") || slider->getTitle().startsWith ("Volume")) {
                    INFO ("slider: " << slider->getTitle());
                    REQUIRE (slider->getWantsKeyboardFocus());
                    REQUIRE_FALSE (slider->getMouseClickGrabsKeyboardFocus());
                    ++reachable;
                }
            }
            REQUIRE (reachable == 2);
        }
    }

    GIVEN ("a send knob")
    {
        auto aux = engine->getAudioTrackContainer()->addAuxBus ("Reverb");
        REQUIRE (aux != nullptr);
        SendKnobComponent knob (MixerContext { engine.ptr(), {}, {} }, track->getId(), 0, aux->getId(), "Reverb");

        std::vector<Slider*> sliders;
        collectSliders (knob, sliders);
        REQUIRE (sliders.size() == 1);

        THEN ("it is left out of the Tab order: it takes no change that is not a drag")
        {
            REQUIRE_FALSE (sliders.front()->getWantsKeyboardFocus());
            REQUIRE (KeyboardFocusTraverser().getAllComponents (&knob).empty());
        }
    }

    LookAndFeel::setDefaultLookAndFeel (nullptr);
}

SCENARIO ("the focused control is outlined once the keyboard moves the focus", "[interface][accessibility][focus]")
{
    const ScopedJuceInitialiser_GUI gui;

    Component root;
    root.setSize (400, 300);
    ButtonPanel panel (1, "Transport", 2);
    panel.setTopLeftPosition (20, 40);
    root.addAndMakeVisible (panel);
    TextButton outside ("Outside");
    root.addAndMakeVisible (outside);

    keyboardFocus::FocusRing ring (root);
    auto* button = panel.buttons[1];

    GIVEN ("a focus that the mouse moved")
    {
        ring.showFor (button);

        THEN ("nothing is outlined")
        {
            REQUIRE_FALSE (ring.isKeyboardInUse());
            REQUIRE (ring.getOutlinedControl() == nullptr);
            REQUIRE_FALSE (ring.isVisible());
        }
    }

    GIVEN ("a focus that a key moved")
    {
        ring.keyboardUsed();
        ring.showFor (button);

        THEN ("the control is outlined, just outside its edges")
        {
            REQUIRE (ring.getOutlinedControl() == button);
            REQUIRE (ring.getBounds() == root.getLocalArea (button, button->getLocalBounds()).expanded (keyboardFocus::FocusRing::thickness));
        }

        THEN ("the outline takes no mouse and is nothing a screen reader reads")
        {
            REQUIRE_FALSE (ring.hitTest (1, 1));
            REQUIRE_FALSE (ring.isAccessible());
            REQUIRE_FALSE (ring.getWantsKeyboardFocus());
        }

        WHEN ("the focus goes on to a control in no panel, or to nothing")
        {
            ring.showFor (&outside);

            THEN ("the outline goes")
            {
                REQUIRE (ring.getOutlinedControl() == nullptr);
                ring.showFor (button);
                REQUIRE (ring.getOutlinedControl() == button);
                ring.showFor (nullptr);
                REQUIRE (ring.getOutlinedControl() == nullptr);
            }
        }

        WHEN ("the mouse is pressed")
        {
            ring.mouseDown (pressOn (*button));

            THEN ("the outline goes, and stays away for the focus that click gives")
            {
                REQUIRE (ring.getOutlinedControl() == nullptr);
                ring.showFor (button);
                REQUIRE (ring.getOutlinedControl() == nullptr);
            }

            AND_WHEN ("a key moves the focus again")
            {
                ring.keyboardUsed();
                ring.showFor (button);

                THEN ("the outline is back")
                {
                    REQUIRE (ring.getOutlinedControl() == button);
                }
            }
        }
    }
}

SCENARIO ("a control that takes the focus is scrolled into view", "[interface][accessibility][focus]")
{
    const ScopedJuceInitialiser_GUI gui;

    Viewport viewport;
    viewport.setScrollBarsShown (false, false);
    viewport.setSize (100, 50);

    Component content;
    content.setSize (400, 50);
    TextButton first ("First"), distant ("Distant"), wide ("Wide");
    first.setBounds (0, 0, 40, 50);
    distant.setBounds (300, 0, 40, 50);
    wide.setBounds (150, 0, 250, 50);   // wider than the view
    content.addAndMakeVisible (first);
    content.addAndMakeVisible (distant);
    content.addAndMakeVisible (wide);
    viewport.setViewedComponent (&content, false);

    GIVEN ("a control right of what the viewport shows")
    {
        keyboardFocus::scrollIntoView (distant);

        THEN ("the view moves no further than shows it whole")
        {
            REQUIRE (viewport.getViewPositionX() == 240);   // its right edge at the view's
        }

        WHEN ("it is asked for again")
        {
            keyboardFocus::scrollIntoView (distant);

            THEN ("the view stays")
            {
                REQUIRE (viewport.getViewPositionX() == 240);
            }
        }

        WHEN ("a control left of the view takes the focus")
        {
            keyboardFocus::scrollIntoView (first);

            THEN ("the view goes back to it")
            {
                REQUIRE (viewport.getViewPositionX() == 0);
            }
        }
    }

    GIVEN ("a control wider than the view")
    {
        keyboardFocus::scrollIntoView (wide);

        THEN ("the view is left where it is")
        {
            REQUIRE (viewport.getViewPositionX() == 0);
        }
    }
}
