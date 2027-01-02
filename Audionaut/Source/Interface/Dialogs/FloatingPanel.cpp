//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "FloatingPanel.h"

#include "Interface/ColourIds.h"

// the parts every platform shares; the native window lives in FloatingPanel_mac.mm on macOS, here elsewhere

bool FloatingPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) {
        requestClose();
        return true;
    }
    return false;
}

void FloatingPanel::childBoundsChanged (juce::Component* child)
{
    if (child == content.get() && ! settingSize && (child->getWidth() != getWidth() || child->getHeight() != getHeight())) {
        juce::ScopedValueSetter<bool> guard (followingContent, true);
        setSize (child->getWidth(), child->getHeight());   // the content grew or shrank: the panel follows
    }
}

void FloatingPanel::setPanelSize (int width, int height)
{
    juce::ScopedValueSetter<bool> guard (openingSize, true);
    setSize (width, height);
}

void FloatingPanel::resized()
{
    if (content != nullptr) {
        juce::ScopedValueSetter<bool> guard (settingSize, true);
        content->setBounds (getLocalBounds());
    }
    applySizeToNative();

    if (! openingSize && onResized != nullptr)
        onResized (getWidth(), getHeight(), ! followingContent);
}

void FloatingPanel::nativeMovedTo (juce::Point<int> topLeft)
{
    const auto userMoved = ! placing && topLeft != lastTopLeft;
    lastTopLeft = topLeft;
    if (userMoved && onMoved != nullptr)
        onMoved (topLeft);
}

void FloatingPanel::requestClose()
{
    if (onUserClosed != nullptr)
        onUserClosed();

    juce::MessageManager::callAsync ([safeThis = juce::Component::SafePointer<FloatingPanel> (this)]
    {
        if (safeThis != nullptr)
            safeThis->owner.reset();
    });
}

#if ! JUCE_MAC

//==============================================================================
struct FloatingPanel::Native final : public juce::DocumentWindow,
                                     private juce::Timer
{
    Native (FloatingPanel& panel_, const juce::String& title, juce::KeyListener* shortcuts, bool resizable) :
        juce::DocumentWindow (title, panel_.findColour (audium::secondaryBackgroundColourId), juce::DocumentWindow::closeButton, false),
        panel (panel_)
    {
        setUsingNativeTitleBar (true);
        setResizable (resizable, false);
        setContentNonOwned (&panel, true);   // the window follows the panel's size; resized by the user, it sizes the panel
        setAlwaysOnTop (true);
        if (shortcuts != nullptr)
            addKeyListener (shortcuts);   // the window takes the keys while nothing inside has the focus
        centreAroundComponent (juce::Component::getCurrentlyFocusedComponent(), getWidth(), getHeight());
        addToDesktop();   // only now, the constructor would not see the style flags below
        setVisible (true);
        startTimerHz (4);
    }

    ~Native() override
    {
        clearContentComponent();
    }

    int getDesktopWindowStyleFlags() const override
    {
        // off the taskbar: on Windows that makes it a tool window, with the slim caption
        return juce::DocumentWindow::getDesktopWindowStyleFlags() & ~juce::ComponentPeer::windowAppearsOnTaskbar;
    }

    void closeButtonPressed() override
    {
        panel.requestClose();
    }

    void moved() override
    {
        juce::DocumentWindow::moved();
        panel.nativeMovedTo (getPosition());
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        return panel.keyPressed (key) || juce::DocumentWindow::keyPressed (key);
    }

    void timerCallback() override
    {
        // on top of this app only: out of sight while another app is in front
        const auto foreground = juce::Process::isForegroundProcess();
        if (isVisible() != foreground)
            setVisible (foreground);
    }

    FloatingPanel& panel;
};

//==============================================================================
FloatingPanel::FloatingPanel (const juce::String& title, juce::Component* content_, std::unique_ptr<juce::Component>& ownerPointer,
                              juce::KeyListener* shortcuts, bool userResizable_) :
    owner (ownerPointer),
    content (content_),
    userResizable (userResizable_)
{
    addAndMakeVisible (content.get());
    setSize (content->getWidth(), content->getHeight());
    {
        juce::ScopedValueSetter<bool> guard (placing, true);
        native = std::make_unique<Native> (*this, title, shortcuts, userResizable);
    }
    lastTopLeft = native->getPosition();
    owner.reset (this);
}

FloatingPanel::~FloatingPanel()
{
    native.reset();
}

void FloatingPanel::setResizeLimits (int minimumWidth, int minimumHeight, int maximumWidth, int maximumHeight)
{
    if (native != nullptr)
        native->setResizeLimits (minimumWidth, minimumHeight, maximumWidth, maximumHeight);
}

void FloatingPanel::setUserResizable (bool shouldBeResizable)
{
    if (userResizable == shouldBeResizable)
        return;
    userResizable = shouldBeResizable;
    juce::ScopedValueSetter<bool> guard (placing, true);   // the window may be made anew for it: no move of the user's
    native->setResizable (userResizable, false);
    lastTopLeft = native->getPosition();
}

void FloatingPanel::applySizeToNative()
{
    // nothing to do: the panel is the window's content, and the window sizes itself to it
}

void FloatingPanel::setTopLeft (juce::Point<int> topLeft)
{
    juce::ScopedValueSetter<bool> guard (placing, true);
    native->setTopLeftPosition (topLeft);
    lastTopLeft = topLeft;
}

void FloatingPanel::bringToFront()
{
    native->setVisible (true);
    native->toFront (true);
}

#endif
