//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Engine/AudiumEngine.h"
#include "Engine/Link/LinkEngine.hpp"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Util/Preferences.h"

/**
 * The Settings dialog's Link tab: whether the main mix, the tracks and the
 * aux returns are offered to the Link session as Link Audio channels. Off unless the user turns it on,
 * since it makes them available to every Link Audio device on the local
 * network. Stored immediately, like the other tabs, and applied to the
 * engine at once; the static reader hands the stored value to the engine at
 * startup.
 */
class LinkSettingsComponent : public juce::Component
{
public:
    LinkSettingsComponent (std::shared_ptr<audium::AudiumEngine> engine_, audium::Preferences& preferences_) :
        engine (std::move (engine_)),
        preferences (preferences_)
    {
        sendMainToggle = std::make_unique<juce::ToggleButton> (TRANS ("Send audio with Link Audio"));
        sendMainToggle->onClick = [this] { applyAndStore(); };
        addAndMakeVisible (sendMainToggle.get());

        descriptionLabel.setText (TRANS ("While Link is on, Link Audio devices on the local network - Ableton Live "
                                         "from 12.4, Push - find the main mix, every track and every aux return as "
                                         "channels of \"Audionaut\" and receive them in time with the session. Audio "
                                         "is only sent while a device listens to it."),
                                  juce::dontSendNotification);
        descriptionLabel.setFont (juce::FontOptions (AudiumLookAndFeel::defaultFontSize));
        descriptionLabel.setColour (juce::Label::textColourId,
                                    findColour (juce::Label::textColourId).withAlpha (0.7f));
        descriptionLabel.setJustificationType (juce::Justification::topLeft);
        addAndMakeVisible (descriptionLabel);

        setSize (500, 200);
    }

    /** The stored setting for LinkEngine::setLinkAudioEnabled: off unless it was turned on. */
    static bool readLinkAudioEnabled (audium::Preferences& preferences)
    {
        return preferences.getValue (audium::PreferenceKeys::linkAudioEnabled, "false") == "true";
    }

    void refreshFromPreferences()
    {
        sendMainToggle->setToggleState (readLinkAudioEnabled (preferences), juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (findColour (juce::ResizableWindow::backgroundColourId));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 5);
        const auto h = 23;

        sendMainToggle->setBounds (r.removeFromTop (h));
        r.removeFromTop (h / 4);
        descriptionLabel.setBounds (r.removeFromTop (4 * h).withTrimmedLeft (h + 4));
    }

private:
    void applyAndStore()
    {
        const auto enabled = sendMainToggle->getToggleState();
        engine->getPlayListScheduler()->getLinkEngine()->setLinkAudioEnabled (enabled);
        preferences.setValue (audium::PreferenceKeys::linkAudioEnabled, enabled ? "true" : "false");
        preferences.synchronize();
    }

    std::shared_ptr<audium::AudiumEngine> engine;
    audium::Preferences& preferences;

    std::unique_ptr<juce::ToggleButton> sendMainToggle;
    juce::Label descriptionLabel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LinkSettingsComponent)
};
