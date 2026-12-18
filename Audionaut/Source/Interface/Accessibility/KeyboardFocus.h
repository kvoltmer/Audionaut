//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

/**
    The keyboard's way through the main window.

    The window is made of panels: the header, the channel column, the
    arrangement, the mixer and the right panel. Each is a keyboard focus
    container with a title, so Tab and Shift+Tab walk the controls of one
    panel and wrap inside it, and a screen reader names the panel the focus
    is in. F6 and Shift+F6 go from panel to panel (focusPanelAfter).

    A panel says that it is one with makeFocusPanel() in its constructor.
    The panels are found by that mark, not kept in a list: the channel
    column and the arrangement are made anew on a rebuild.
*/
namespace audium::keyboardFocus
{

/** Makes the component one of the window's panels: a titled keyboard focus
    container. The order is its place among the panels, from 1. */
void makeFocusPanel (juce::Component& panel, int order, const juce::String& title);

/** The panels under the root that are visible and hold a control that takes
    the focus, in their order. */
std::vector<juce::Component*> findFocusPanels (juce::Component& root);

/** The panel the component is in, or nullptr. */
juce::Component* findFocusPanelOf (const juce::Component* component);

/** The control F6 goes to: the first one of the panel after (or before) the
    one that holds `from`, around the ends; with `from` in no panel the first
    panel's (or the last one's). Nullptr where there is no panel. */
juce::Component* focusPanelAfter (juce::Component& root, const juce::Component* from, bool forwards);

/** A slider takes no focus by default. This one is reached with Tab, and
    the arrow keys then change its value. A click still gives it no focus,
    so the arrow keys of a mouse user stay with what they did before. */
void makeKeyboardReachable (juce::Slider& slider);

/** Scrolls every viewport the component is in no further than it needs to
    be seen whole. One larger than the view is left where it is. */
void scrollIntoView (juce::Component& component);

/**
    The outline around the control that has the keyboard focus.

    Shown only while the keyboard is what moves the focus: keyboardUsed()
    turns it on (Tab, F6), a mouse press anywhere under the root turns it
    off. A mouse user never sees it. The control it goes to is scrolled into
    view first.

    A child of the root, above its siblings; it takes no mouse and is not
    part of what a screen reader reads.
*/
class FocusRing final : public juce::Component,
                        private juce::FocusChangeListener,
                        private juce::Timer
{
public:
    static constexpr int thickness = 2;

    explicit FocusRing (juce::Component& root);
    ~FocusRing() override;

    /// The focus is being moved by key: the outline shows from here on.
    void keyboardUsed();

    /// Whether the outline would show for a focused control (the last input that moved the focus was a key).
    bool isKeyboardInUse() const noexcept { return keyboardInUse; }

    /// The outline for this control, or none for nullptr. What a focus change does; public for the tests,
    /// which have no window to hold a focus.
    void showFor (juce::Component* control);

    /// The control outlined right now, or nullptr.
    juce::Component* getOutlinedControl() const noexcept { return isVisible() ? outlined.getComponent() : nullptr; }

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;   ///< as the root's listener: any press under it

private:
    void globalFocusChanged (juce::Component* focused) override;
    void timerCallback() override;
    void follow();

    juce::Component& root;
    juce::Component::SafePointer<juce::Component> outlined;
    bool keyboardInUse = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FocusRing)
};

} // namespace audium::keyboardFocus
