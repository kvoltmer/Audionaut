//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Engine/Group/AudioTrack.h"
#include "Interface/Models/RowNames.h"

/**
    The names a screen reader says for controls that show no words of their
    own: a dial, a fader, a key marked "S".

    A slider, a combo box and a text field are silent without a title, and a
    key reads its one letter. A control of a channel names the channel too -
    there is one "Solo" per channel, and the name is all that tells them apart.
*/
namespace audium::accessibleTitles
{

/**
    Gives @p control its title and tells a screen reader when it changed, as
    it does when a track is renamed or a row comes to show another channel.
*/
inline void set (juce::Component& control, const juce::String& title)
{
    if (control.getTitle() == title)
        return;

    control.setTitle (title);

    if (auto* handler = control.getAccessibilityHandler())
        handler->notifyAccessibilityEvent (juce::AccessibilityEvent::titleChanged);
}

/// "Solo, Drums, channel 2"; @p channelRow counts from 0.
inline juce::String forChannelControl (const juce::String& controlName, const AudioTrack& track, int channelRow)
{
    return controlName + ", " + rowNames::forChannel (track, channelRow);
}

/// "Fold, Drums"
inline juce::String forTrackControl (const juce::String& controlName, const AudioTrack& track)
{
    return controlName + ", " + rowNames::forTrack (track);
}

/// The four keys and two controls every channel has, by what they do.
inline juce::String recordEnable()  { return TRANS ("Record enable"); }
inline juce::String inputMonitor()  { return TRANS ("Input monitor"); }
inline juce::String solo()          { return TRANS ("Solo"); }
inline juce::String mute()          { return TRANS ("Mute"); }
inline juce::String pan()           { return TRANS ("Pan"); }
inline juce::String volume()        { return TRANS ("Volume"); }

} // namespace audium::accessibleTitles
