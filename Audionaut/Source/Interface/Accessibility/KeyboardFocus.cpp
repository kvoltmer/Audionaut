//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "KeyboardFocus.h"

#include "Interface/ColourIds.h"

namespace audium::keyboardFocus
{

namespace
{
    const juce::Identifier panelOrderProperty ("audiumFocusPanelOrder");

    int panelOrder (const juce::Component& component)
    {
        return static_cast<int> (component.getProperties().getWithDefault (panelOrderProperty, 0));
    }

    bool isPanel (const juce::Component& component)
    {
        return panelOrder (component) > 0;
    }

    /// The first control of the panel that takes the focus, or nullptr.
    juce::Component* firstControlOf (juce::Component& panel)
    {
        return juce::KeyboardFocusTraverser().getDefaultComponent (&panel);
    }

    void collectPanels (juce::Component& parent, std::vector<juce::Component*>& panels)
    {
        for (auto* child : parent.getChildren()) {
            if (! child->isVisible())
                continue;

            if (isPanel (*child)) {
                if (firstControlOf (*child) != nullptr)
                    panels.push_back (child);
            }
            else {
                collectPanels (*child, panels);
            }
        }
    }
}

void makeFocusPanel (juce::Component& panel, int order, const juce::String& title)
{
    jassert (order > 0);
    panel.getProperties().set (panelOrderProperty, order);
    panel.setTitle (title);
    panel.setFocusContainerType (juce::Component::FocusContainerType::keyboardFocusContainer);
    panel.setExplicitFocusOrder (order);   // the order a screen reader walks the panels in
}

std::vector<juce::Component*> findFocusPanels (juce::Component& root)
{
    std::vector<juce::Component*> panels;
    collectPanels (root, panels);
    std::stable_sort (panels.begin(), panels.end(),
                      [] (const juce::Component* a, const juce::Component* b) { return panelOrder (*a) < panelOrder (*b); });
    return panels;
}

juce::Component* findFocusPanelOf (const juce::Component* component)
{
    for (auto* c = const_cast<juce::Component*> (component); c != nullptr; c = c->getParentComponent())
        if (isPanel (*c))
            return c;

    return nullptr;
}

juce::Component* focusPanelAfter (juce::Component& root, const juce::Component* from, bool forwards)
{
    const auto panels = findFocusPanels (root);
    if (panels.empty())
        return nullptr;

    const auto count = static_cast<int> (panels.size());
    const auto current = std::find (panels.begin(), panels.end(), findFocusPanelOf (from));

    auto index = forwards ? 0 : count - 1;
    if (current != panels.end())
        index = (static_cast<int> (current - panels.begin()) + (forwards ? 1 : count - 1)) % count;

    return firstControlOf (*panels[static_cast<size_t> (index)]);
}

void makeKeyboardReachable (juce::Slider& slider)
{
    slider.setWantsKeyboardFocus (true);
    slider.setMouseClickGrabsKeyboardFocus (false);
}

void scrollIntoView (juce::Component& component)
{
    for (auto* parent = component.getParentComponent(); parent != nullptr; parent = parent->getParentComponent()) {
        auto* viewport = dynamic_cast<juce::Viewport*> (parent);
        auto* viewed = viewport != nullptr ? viewport->getViewedComponent() : nullptr;
        if (viewed == nullptr || ! viewed->isParentOf (&component))
            continue;

        const auto area = viewed->getLocalArea (&component, component.getLocalBounds());
        const auto view = viewport->getViewArea();

        // no further than needed along each axis; what does not fit the view stays where it is
        const auto along = [] (int start, int end, int viewStart, int viewLength)
        {
            if (end - start > viewLength)
                return viewStart;
            if (start < viewStart)
                return start;
            if (end > viewStart + viewLength)
                return end - viewLength;
            return viewStart;
        };

        const juce::Point<int> position (along (area.getX(), area.getRight(), view.getX(), view.getWidth()),
                                         along (area.getY(), area.getBottom(), view.getY(), view.getHeight()));
        if (position != view.getPosition())
            viewport->setViewPosition (position);
    }
}

//==============================================================================
FocusRing::FocusRing (juce::Component& root_) : root (root_)
{
    setInterceptsMouseClicks (false, false);
    setWantsKeyboardFocus (false);
    setAccessible (false);
    setAlwaysOnTop (true);
    root.addChildComponent (this);
    root.addMouseListener (this, true);
    juce::Desktop::getInstance().addFocusChangeListener (this);
}

FocusRing::~FocusRing()
{
    juce::Desktop::getInstance().removeFocusChangeListener (this);
    root.removeMouseListener (this);
}

void FocusRing::keyboardUsed()
{
    if (std::exchange (keyboardInUse, true))
        return;

    showFor (juce::Component::getCurrentlyFocusedComponent());
}

void FocusRing::showFor (juce::Component* control)
{
    // only what sits in a panel: not the window, not the root, not a dialog's control
    const auto wanted = keyboardInUse && control != nullptr && control != this
                        && root.isParentOf (control) && findFocusPanelOf (control) != nullptr;

    if (! wanted) {
        outlined = nullptr;
        stopTimer();
        setVisible (false);
        return;
    }

    if (outlined != control) {
        outlined = control;
        scrollIntoView (*control);
    }

    follow();
    setVisible (true);
    toFront (false);
    startTimerHz (20);   // the control may move under it: a scroll, a relayout
}

void FocusRing::follow()
{
    if (auto* control = outlined.getComponent())
        setBounds (root.getLocalArea (control, control->getLocalBounds()).expanded (thickness));
}

void FocusRing::paint (juce::Graphics& g)
{
    g.setColour (juce::Colour (audium::toggledOnColour));
    g.drawRect (getLocalBounds(), thickness);
}

void FocusRing::mouseDown (const juce::MouseEvent&)
{
    keyboardInUse = false;
    showFor (nullptr);
}

void FocusRing::globalFocusChanged (juce::Component* focused)
{
    showFor (focused);
}

void FocusRing::timerCallback()
{
    if (outlined == nullptr || ! outlined->isShowing())
        showFor (nullptr);   // it went away without the focus saying so: a rebuild
    else
        follow();
}

} // namespace audium::keyboardFocus
