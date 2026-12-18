//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

/**
    What a screen reader gets for the controls Audionaut paints itself.

    A juce::Button or a juce::Slider tells a screen reader what it is and
    what it does. A plain juce::Component that paints a name and takes a
    click tells it nothing: it is an unnamed group. Such a component returns
    one of these from createAccessibilityHandler():

      - makeButton() for what a click works: it has a name, and the screen
        reader can press it;
      - makeReadOnlyValue() for what only shows a value, a meter or a label;
      - makeText() for a painted text.

    The names are asked for when the screen reader reads them, so they follow
    a rename without the handler being made again; a component whose name
    changed says so with titleChanged().
*/
namespace audium::accessibleControls
{

/** A painted control a click works. */
struct Button
{
    /// What the screen reader says for it.
    std::function<juce::String()> title;

    /// What a plain click does.
    std::function<void()> press;

    /// Opens the control's menu, where it has one of its own.
    std::function<void()> showMenu = {};

    /// A sentence more, read after the name; the tooltip, as a rule.
    std::function<juce::String()> help = {};

    /// Set for what a click selects: whether it is selected now.
    std::function<bool()> isSelected = {};
};

namespace detail
{
    inline juce::AccessibilityActions actionsOf (const Button& button)
    {
        juce::AccessibilityActions actions;

        if (button.press)
            actions.addAction (juce::AccessibilityActionType::press, button.press);

        if (button.showMenu)
            actions.addAction (juce::AccessibilityActionType::showMenu, button.showMenu);

        return actions;
    }

    class ButtonHandler final : public juce::AccessibilityHandler
    {
    public:
        ButtonHandler (juce::Component& component, Button button_)
            : juce::AccessibilityHandler (component, juce::AccessibilityRole::button, actionsOf (button_)),
              button (std::move (button_))
        {
        }

        juce::String getTitle() const override
        {
            return button.title ? button.title() : juce::AccessibilityHandler::getTitle();
        }

        juce::String getHelp() const override
        {
            return button.help ? button.help() : juce::AccessibilityHandler::getHelp();
        }

        juce::AccessibleState getCurrentState() const override
        {
            auto state = juce::AccessibilityHandler::getCurrentState();

            if (! button.isSelected)
                return state;

            state = state.withSelectable();
            return button.isSelected() ? state.withSelected() : state;
        }

    private:
        const Button button;
    };

    class TextValue final : public juce::AccessibilityTextValueInterface
    {
    public:
        explicit TextValue (std::function<juce::String()> value_) : value (std::move (value_)) {}

        bool isReadOnly() const override                        { return true; }
        juce::String getCurrentValueAsString() const override   { return value(); }
        void setValueAsString (const juce::String&) override    {}

    private:
        const std::function<juce::String()> value;
    };

    class TitledHandler final : public juce::AccessibilityHandler
    {
    public:
        TitledHandler (juce::Component& component, juce::AccessibilityRole role,
                       std::function<juce::String()> title_,
                       juce::AccessibilityActions actions = {},
                       juce::AccessibilityHandler::Interfaces interfaces = {})
            : juce::AccessibilityHandler (component, role, std::move (actions), std::move (interfaces)),
              title (std::move (title_))
        {
        }

        juce::String getTitle() const override
        {
            return title ? title() : juce::AccessibilityHandler::getTitle();
        }

    private:
        const std::function<juce::String()> title;
    };
}

/** For a component a click works: a button with the name @p button gives. */
inline std::unique_ptr<juce::AccessibilityHandler> makeButton (juce::Component& component, Button button)
{
    return std::make_unique<detail::ButtonHandler> (component, std::move (button));
}

/**
    For a component that shows a value and takes none: a meter, a readout.
    @p press, where given, is what a click does - a readout that opens to be
    typed into.
*/
inline std::unique_ptr<juce::AccessibilityHandler> makeReadOnlyValue (juce::Component& component,
                                                                       juce::AccessibilityRole role,
                                                                       std::function<juce::String()> title,
                                                                       std::function<juce::String()> value,
                                                                       std::function<void()> press = {})
{
    juce::AccessibilityActions actions;

    if (press)
        actions.addAction (juce::AccessibilityActionType::press, std::move (press));

    return std::make_unique<detail::TitledHandler> (component, role, std::move (title), std::move (actions),
                                                    juce::AccessibilityHandler::Interfaces { std::make_unique<detail::TextValue> (std::move (value)) });
}

/** For a component that paints a text and does nothing a button would. */
inline std::unique_ptr<juce::AccessibilityHandler> makeText (juce::Component& component, std::function<juce::String()> text)
{
    return std::make_unique<detail::TitledHandler> (component, juce::AccessibilityRole::staticText, std::move (text));
}

/** Tells a screen reader that the name of @p component is another now. */
inline void titleChanged (juce::Component& component)
{
    if (auto* handler = component.getAccessibilityHandler())
        handler->notifyAccessibilityEvent (juce::AccessibilityEvent::titleChanged);
}

} // namespace audium::accessibleControls
