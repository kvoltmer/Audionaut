//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

namespace audium {

/**
    Tells a tap of the Alt key - pressed and released with nothing in between -
    from Alt held as a modifier for a key or a mouse gesture.

    On Windows and Linux a tap of Alt opens the menu bar. The window feeds
    every change of the modifier keys in here, and reports any key press or
    mouse press through otherInput(): Alt+drag copies a clip, and letting go
    of Alt after such a drag must not open a menu.
*/
class AltKeyTap
{
public:
    /** Returns true when this change completes a tap. */
    bool modifiersChanged (const juce::ModifierKeys& modifiers)
    {
        const auto altOnly = modifiers.isAltDown()
                             && ! modifiers.isCtrlDown()
                             && ! modifiers.isShiftDown()
                             && ! modifiers.isCommandDown()
                             && ! modifiers.isAnyMouseButtonDown();

        if (altOnly) {
            // a repeat of the held key leaves a spoilt tap spoilt
            if (! altIsDown)
                pending = true;

            altIsDown = true;
            return false;
        }

        const auto tapped = pending && altIsDown && ! modifiers.isAnyModifierKeyDown()
                            && ! modifiers.isAnyMouseButtonDown();

        pending = false;
        altIsDown = modifiers.isAltDown();
        return tapped;
    }

    /** A key or a mouse button went down: Alt is a modifier this time. */
    void otherInput() { pending = false; }

    /** The keyboard focus went elsewhere, or the window lost or got it back:
        what Alt did in between was not seen, so an Alt that is down now is no
        tap when it is let go (Alt+Tab to another window and back). */
    void focusChanged (bool altIsDownNow)
    {
        pending = false;
        altIsDown = altIsDownNow;
    }

private:
    bool altIsDown = false;
    bool pending = false;
};

} // namespace audium
