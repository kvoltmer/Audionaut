//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "MixerStripElements.h"

#include "Interface/ColourIds.h"
#include "Engine/Playback/AudioBusInterface.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Interface/Accessibility/AccessibleTitles.h"
#include "Interface/Accessibility/AccessibleControls.h"
#include "Interface/Accessibility/KeyboardFocus.h"

using namespace audium;
using namespace MixerLayout;

//==============================================================================
StripSends::StripSends (StripChannel channel_) : channel (std::move (channel_)) {}

void StripSends::refresh()
{
    const auto& buses = channel.context.container().getAuxBuses().getBuses();

    // the knobs follow the aux buses: rebuilt when the set changed, renamed otherwise
    auto same = knobs.size() == buses.size();
    for (size_t i = 0; same && i < knobs.size(); ++i)
        same = knobs[i]->getAuxId() == buses[i]->getId();
    if (! same) {
        knobs.clear();
        for (const auto& bus : buses) {
            knobs.push_back (std::make_unique<SendKnobComponent> (channel.context, channel.track->getId(), channel.channelNumber,
                                                                  bus->getId(), juce::String (bus->getName())));
            addAndMakeVisible (knobs.back().get());
        }
        resized();
    }

    for (size_t i = 0; i < knobs.size(); ++i) {
        knobs[i]->setAuxName (juce::String (buses[i]->getName()));
        knobs[i]->refresh();
    }
}

void StripSends::resized()
{
    auto bounds = getLocalBounds();
    const auto columnWidth = bounds.getWidth() / sendKnobsPerRow;
    for (size_t i = 0; i < knobs.size(); ++i) {
        const auto row = static_cast<int> (i) / sendKnobsPerRow;
        const auto column = static_cast<int> (i) % sendKnobsPerRow;
        knobs[i]->setBounds (bounds.getX() + column * columnWidth, bounds.getY() + row * (SendKnobComponent::height + sectionGap), columnWidth, SendKnobComponent::height);
    }
}

//==============================================================================
/// One route: its name, red when the device cannot provide it; click opens the routing menu.
class StripIo::RouteButton : public juce::Component,
                             public juce::SettableTooltipClient
{
public:
    explicit RouteButton (std::function<void()> onClick_) : onClick (std::move (onClick_))
    {
        setRepaintsOnMouseActivity (true);
    }

    /// How the route reads: there, not on this device by default (dim), or chosen and missing (red).
    enum class State { available, missing, unavailable };

    /// @p spokenTitle is what a screen reader says for the route: which it is, of which channel, and where it goes.
    void set (const juce::String& newText, State newState, const juce::String& tooltip, const juce::String& spokenTitle)
    {
        text = newText;
        state = newState;
        setTooltip (tooltip);
        repaint();

        if (spoken != spokenTitle) {
            spoken = spokenTitle;
            audium::accessibleControls::titleChanged (*this);
        }
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        // the click opens the routing menu: it is the press of the route, and its menu
        return audium::accessibleControls::makeButton (*this, { [this] { return spoken; }, onClick, onClick,
                                                                [this] { return getTooltip(); } });
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (findColour (audium::backgroundColourId).darker (0.7f).withAlpha (isMouseOver() ? 0.8f : 1.0f));
        g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 2.0f);
        g.setColour (state == State::unavailable ? juce::Colours::red
                                                 : findColour (audium::defaultTextColourId).withAlpha (state == State::missing ? 0.4f : 0.85f));
        g.setFont (juce::FontOptions (9.0f));
        AudiumLookAndFeel::drawTextWithMiddleEllipsis (g, text, getLocalBounds().reduced (3, 0), juce::Justification::centred);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu())
            juce::NullCheckedInvocation::invoke (onClick);
    }

private:
    std::function<void()> onClick;
    juce::String text;
    juce::String spoken;
    State state = State::available;
};

StripIo::StripIo (StripChannel channel_) : channel (std::move (channel_))
{
    // the channel view's routing menus
    input = std::make_unique<RouteButton> ([this]
    {
        ChannelActions::routingMenu (channel.context.engine, channel.track, channel.channelNumber, true).showMenuAsync (MixerContext::menuOptions (input.get()));
    });
    addAndMakeVisible (input.get());
    output = std::make_unique<RouteButton> ([this]
    {
        ChannelActions::routingMenu (channel.context.engine, channel.track, channel.channelNumber, false).showMenuAsync (MixerContext::menuOptions (output.get()));
    });
    addAndMakeVisible (output.get());
}

StripIo::~StripIo() = default;

void StripIo::refresh()
{
    const auto data = channel.data();
    juce::StringArray inputNames, outputNames;
    if (auto* device = channel.context.engine->getAudioDeviceManager()->getCurrentAudioDevice()) {
        inputNames = device->getInputChannelNames();
        outputNames = device->getOutputChannelNames();
    }

    // the device's own channel name when it has one, a bare number otherwise
    const auto nameOf = [] (const juce::StringArray& names, int index, const juce::String& prefix)
    {
        const auto name = index < names.size() ? names[index].trim() : juce::String();
        return name.isNotEmpty() ? name : prefix + juce::String (index + 1);
    };

    const auto stateOf = [] (int route, bool chosen, int available)
    {
        if (route < available)
            return RouteButton::State::available;
        return chosen ? RouteButton::State::unavailable : RouteButton::State::missing;
    };

    // "Input, Drums, channel 1: Mic 1", and that the device lacks it where it does - the colour says that to the eye
    const auto spoken = [this] (const juce::String& kind, const juce::String& route, RouteButton::State state)
    {
        const auto title = audium::accessibleTitles::forChannelControl (kind, *channel.track, channel.channelNumber) + ": " + route;
        return state == RouteButton::State::available ? title : title + ", " + TRANS ("not on this device");
    };

    if (data.hasTrackInput()) {
        // another track: its name and which of its channels, or the side of its stereo output
        const auto sourceName = ChannelActions::trackInputName (channel.track->getAudioTrackContainer(), data);
        const auto inName = sourceName.isNotEmpty() ? sourceName : TRANS ("no track");
        const auto inState = sourceName.isNotEmpty() ? RouteButton::State::available : RouteButton::State::unavailable;
        const auto title = audium::accessibleTitles::forChannelControl (TRANS ("Input"), *channel.track, channel.channelNumber) + ": " + inName;
        input->set (inName, inState, TRANS ("Input: another track, after its inserts and its fader"),
                    inState == RouteButton::State::available ? title : title + ", " + TRANS ("not in this project"));
    }
    else {
        const auto in = AudioChannelData::effectiveInputChannel (data);
        const auto inName = nameOf (inputNames, in, TRANS ("in "));
        const auto inState = stateOf (in, data.inputChannel >= 0, inputNames.size());
        input->set (inName, inState, data.inputChannel < 0 ? TRANS ("Input (default)") : TRANS ("Input"),
                    spoken (TRANS ("Input"), inName, inState));
    }

    if (data.outputChannel == AudioChannelData::internalOnly) {
        output->set (TRANS ("Internal"), RouteButton::State::available, TRANS ("Output: only the tracks that take this channel as their input"),
                     spoken (TRANS ("Output"), TRANS ("Internal only"), RouteButton::State::available));
    }
    else if (data.outputChannel < 0) {
        output->set (TRANS ("Main"), RouteButton::State::available, TRANS ("Output: the main bus"),
                     spoken (TRANS ("Output"), TRANS ("Main"), RouteButton::State::available));
    }
    else {
        const auto outName = nameOf (outputNames, data.outputChannel, TRANS ("out "));
        const auto outState = stateOf (data.outputChannel, true, outputNames.size());
        output->set (outName, outState, TRANS ("Output"), spoken (TRANS ("Output"), outName, outState));
    }
}

void StripIo::resized()
{
    auto bounds = getLocalBounds();
    input->setBounds (bounds.removeFromTop (ioRowHeight));
    output->setBounds (bounds.removeFromTop (ioRowHeight));
}

//==============================================================================
StripPan::StripPan (StripChannel channel_) : channel (std::move (channel_))
{
    // a dial with a pointer and a centre mark, configured like a send knob
    ChannelActions::configurePanSlider (&slider);
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setRotaryParameters (AudiumLookAndFeel::dialStartAngle, AudiumLookAndFeel::dialEndAngle, true);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setMouseDragSensitivity (120);
    audium::keyboardFocus::makeKeyboardReachable (slider);
    slider.onDragStart = [this] { channel.track->onDragStart (channel.channelNumber); };
    slider.onValueChange = [this] { channel.track->setPan (static_cast<float> (slider.getValue()), channel.channelNumber); };
    slider.onDragEnd = [this] { channel.track->onDragEnd ("Set Pan"); };
    channel.context.markKeyChangesUnsaved (slider);
    addAndMakeVisible (slider);
}

void StripPan::refresh()
{
    namespace titles = audium::accessibleTitles;
    titles::set (slider, titles::forChannelControl (titles::pan(), *channel.track, channel.channelNumber));

    const auto data = channel.data();
    slider.setValue (data.pan, juce::dontSendNotification);
    slider.setEnabled (data.outputChannel < 0);   // a direct out bypasses the pan
}

void StripPan::paint (juce::Graphics& g)
{
    g.setColour (findColour (audium::defaultTextColourId).withAlpha (0.85f));
    g.setFont (juce::FontOptions (8.0f));
    g.drawText (TRANS ("Pan"), getLocalBounds().removeFromTop (knobNameHeight), juce::Justification::centred, false);
}

void StripPan::resized()
{
    slider.setBounds (getLocalBounds().withTrimmedTop (knobNameHeight));
}

//==============================================================================
namespace
{
    void styleSmallButton (juce::TextButton& button, juce::Colour onColour)
    {
        button.setColour (juce::TextButton::buttonColourId, juce::Colours::grey);
        button.setColour (juce::TextButton::buttonOnColourId, onColour);
        button.setClickingTogglesState (true);
    }
}

StripButtons::StripButtons (StripChannel channel_) : channel (std::move (channel_))
{
    {
        juce::Path dot;
        dot.addEllipse (0, 0, 5, 5);
        juce::DrawablePath image;
        image.setPath (dot);
        image.setFill (juce::FillType (juce::Colours::red.darker().darker()));
        record.setImages (&image);
    }
    record.setClickingTogglesState (true);
    record.setColour (juce::TextButton::buttonOnColourId, juce::Colours::red.brighter().withAlpha (0.8f));
    record.setColour (juce::TextButton::buttonColourId, juce::Colours::grey);
    record.onClick = [this]
    {
        ChannelActions::setRecordEnabled (channel.context.engine, channel.track, channel.channelNumber, record.getToggleState());   // tells the strips to re-read
    };
    addAndMakeVisible (record);

    styleSmallButton (monitor, findColour (audium::soloColourId));
    monitor.onClick = [this]
    {
        channel.track->onDragStart (channel.channelNumber);
        auto data = channel.data();
        data.monitor = monitor.getToggleState();
        channel.track->setChannelData (channel.channelNumber, data);
        channel.track->onDragEnd ("Monitor");
    };
    addAndMakeVisible (monitor);

    styleSmallButton (solo, findColour (audium::soloColourId));
    solo.onClick = [this]
    {
        channel.track->onDragStart (channel.channelNumber);
        channel.track->setSolo (solo.getToggleState(), channel.channelNumber);
        channel.track->onDragEnd ("Solo");
    };
    addAndMakeVisible (solo);

    styleSmallButton (mute, findColour (audium::muteColourId));
    mute.onClick = [this]
    {
        channel.track->onDragStart (channel.channelNumber);
        channel.track->setMute (mute.getToggleState(), channel.channelNumber);
        channel.track->onDragEnd ("Mute");
    };
    addAndMakeVisible (mute);

    // console keys: the shadow under a raised one is painted here, so a change of state repaints the whole element
    for (auto* button : std::initializer_list<juce::Button*> { &record, &monitor, &solo, &mute }) {
        button->getProperties().set (AudiumLookAndFeel::consoleButtonProperty, true);
        button->onStateChange = [this] { repaint(); };
    }
}

void StripButtons::refresh()
{
    namespace titles = audium::accessibleTitles;
    titles::set (record,  titles::forChannelControl (titles::recordEnable(), *channel.track, channel.channelNumber));
    titles::set (monitor, titles::forChannelControl (titles::inputMonitor(), *channel.track, channel.channelNumber));
    titles::set (solo,    titles::forChannelControl (titles::solo(), *channel.track, channel.channelNumber));
    titles::set (mute,    titles::forChannelControl (titles::mute(), *channel.track, channel.channelNumber));

    const auto data = channel.data();
    const auto anySolo = channel.context.container().anyChannelSolo();
    mute.setEnabled (! anySolo);
    mute.setToggleState (data.mute || (anySolo && ! data.solo), juce::dontSendNotification);
    solo.setToggleState (data.solo, juce::dontSendNotification);
    monitor.setToggleState (data.monitor, juce::dontSendNotification);
    record.setToggleState (data.record, juce::dontSendNotification);
    repaint();   // the shadows follow the toggle states
}

void StripButtons::paint (juce::Graphics& g)
{
    AudiumLookAndFeel::drawConsoleButtonShadows (g, { &record, &monitor, &solo, &mute });
}

void StripButtons::resized()
{
    auto bounds = getLocalBounds();
    const auto placePair = [&bounds] (juce::Component& left, juce::Component& right)
    {
        auto row = bounds.removeFromTop (buttonRowHeight).withSizeKeepingCentre (2 * buttonWidth + buttonGap, buttonRowHeight);
        left.setBounds (row.removeFromLeft (buttonWidth));
        row.removeFromLeft (buttonGap);
        right.setBounds (row);
        bounds.removeFromTop (buttonGap);
    };
    bounds.removeFromTop (buttonGap);
    placePair (record, monitor);
    placePair (solo, mute);
}

//==============================================================================
StripLevelReadout::StripLevelReadout (juce::Slider& fader_) : fader (fader_)
{
    setFont (AudiumLookAndFeel::withTabularFigures (juce::FontOptions (10.0f)));
    getProperties().set (AudiumLookAndFeel::valueLabelProperty, true);
    setJustificationType (juce::Justification::centred);
    setEditable (true, false, false);
    setWantsKeyboardFocus (false);   // not a stop for Tab, which would open the editor on every strip it passes; the fader before it has the level
    setColour (juce::Label::textWhenEditingColourId, juce::Colours::white);
    setColour (juce::Label::backgroundWhenEditingColourId, juce::Colours::transparentBlack);
    setColour (juce::Label::outlineWhenEditingColourId, juce::Colours::transparentBlack);
    refresh();
}

juce::String StripLevelReadout::spokenLevel() const
{
    return isAtMinimum() ? TRANS ("minus infinity") : number() + " dB";
}

std::unique_ptr<juce::AccessibilityHandler> StripLevelReadout::createAccessibilityHandler()
{
    // the press opens the number to be typed, as a click does
    return audium::accessibleControls::makeButton (*this, {
        [this] { return (getTitle().isNotEmpty() ? getTitle() : TRANS ("Volume")) + ": " + spokenLevel(); },
        [this] { showEditor(); } });
}

bool StripLevelReadout::isAtMinimum() const
{
    return fader.getValue() <= fader.getMinimum();
}

juce::String StripLevelReadout::number() const
{
    if (isAtMinimum())
        return "-inf";

    // always one decimal, so the figures keep their places while the fader moves; no "-0.0"
    const auto tenths = juce::roundToInt (fader.getValue() * 10.0);
    return juce::String (tenths / 10.0, 1);
}

void StripLevelReadout::refresh()
{
    if (! isBeingEdited())
        setText (number(), juce::dontSendNotification);   // the text is the level; paint() puts "vol" before it
}

void StripLevelReadout::paint (juce::Graphics& g)
{
    const auto box = getLocalBounds().reduced (readoutMargin).toFloat();
    const auto corner = 3.0f;

    // recessed, as the level meter's slot, with the faint light edge around it: a dark grey rather than black,
    // and the inner shadow along the top and down the left edge stronger than the slot's, so it shows on that
    g.setColour (juce::Colour (0xff2a2a2a));
    g.fillRoundedRectangle (box, corner);
    {
        juce::Graphics::ScopedSaveState state (g);
        juce::Path outline;
        outline.addRoundedRectangle (box, corner);
        g.reduceClipRegion (outline);

        const auto shadow = juce::Colours::black.withAlpha (0.9f);
        const auto clear = juce::Colours::transparentBlack;
        const auto depth = juce::jmin (7.0f, box.getHeight() * 0.5f);
        g.setGradientFill (juce::ColourGradient (shadow, box.getX(), box.getY(), clear, box.getX(), box.getY() + depth, false));
        g.fillRect (box.withHeight (depth));
        g.setGradientFill (juce::ColourGradient (shadow.withMultipliedAlpha (0.7f), box.getX(), box.getY(), clear, box.getX() + 4.0f, box.getY(), false));
        g.fillRect (box.withWidth (4.0f));
    }
    g.setColour (juce::Colours::white.withAlpha (0.08f));
    g.drawRoundedRectangle (box.expanded (0.5f), corner + 0.5f, 1.0f);

    // "vol" at the left, the level at the right; the editor stands in the level's place
    const auto text = box.toNearestInt().reduced (readoutTextInset, 0);
    g.setColour (juce::Colours::white);
    g.setFont (getFont());
    g.drawText ("vol", text, juce::Justification::centredLeft, false);
    if (! isBeingEdited())
        g.drawText (number(), text, juce::Justification::centredRight, false);
}

void StripLevelReadout::editorShown (juce::TextEditor* editor)
{
    // the number alone to type over, at the right of the box as it stood
    editor->setBounds (getLocalBounds().reduced (readoutMargin).reduced (readoutTextInset, 0));
    editor->setBorder ({});
    editor->setIndents (0, 0);
    editor->setJustification (juce::Justification::centredRight);
    editor->setText (number(), false);
    editor->selectAll();
    editor->setTitle (getTitle().isNotEmpty() ? getTitle() : TRANS ("Volume"));
}

void StripLevelReadout::textWasEdited()
{
    // "-6", "-6.5 dB", "-inf"; anything without a number leaves the level as it is
    const auto typed = getText().toLowerCase().replaceCharacter (',', '.').trim();
    std::optional<double> decibels;
    if (typed == number())
        {}   // return on the number as it stood: the level keeps the fraction the readout rounds away
    else if (typed.contains ("inf"))
        decibels = fader.getMinimum();
    else if (typed.containsAnyOf ("0123456789"))
        decibels = fader.getRange().clipValue (typed.getDoubleValue());

    if (decibels.has_value() && onEdit != nullptr)
        onEdit (*decibels);
    refresh();
}

//==============================================================================
StripFader::StripFader (StripChannel channel_) : channel (std::move (channel_))
{
    AudiumLookAndFeel::configureFaderSlider (&fader);
    fader.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    audium::keyboardFocus::makeKeyboardReachable (fader);
    fader.onDragStart = [this] { channel.track->onDragStart (channel.channelNumber); };
    fader.onValueChange = [this]
    {
        channel.track->setGain (juce::Decibels::decibelsToGain (static_cast<float> (fader.getValue())), channel.channelNumber);
        readout.refresh();
    };
    fader.onDragEnd = [this] { channel.track->onDragEnd ("Set Gain"); };
    channel.context.markKeyChangesUnsaved (fader);
    addAndMakeVisible (fader);

    // a level typed into the readout is one undo step, as a fader drag
    readout.onEdit = [this] (double decibels)
    {
        fader.onDragStart();
        fader.setValue (decibels, juce::sendNotificationSync);
        fader.onDragEnd();
    };
    addAndMakeVisible (readout);

    meter.setScaleShown (true);
    meter.setInterceptsMouseClicks (false, false);   // it may overlap the fader's cap
    addAndMakeVisible (meter);
}

void StripFader::refresh()
{
    auto ch = channel.channel();
    if (ch == nullptr)
        return;

    namespace titles = audium::accessibleTitles;
    titles::set (fader, titles::forChannelControl (titles::volume(), *channel.track, channel.channelNumber));
    titles::set (readout, titles::forChannelControl (titles::volume(), *channel.track, channel.channelNumber));
    busChannel = ch->getChannelNumber() + channel.track->getChannelOffset();

    if (! fader.isMouseButtonDown())
        fader.setValue (LevelMeter::gainToDecebel (channel.data().gain), juce::dontSendNotification);
    readout.refresh();
}

void StripFader::refreshLive()
{
    const auto data = channel.data();
    const auto recording = data.record && ! data.monitor;
    auto bus = channel.context.engine->getAudioBusInterface();
    meter.setGrayscale (recording);
    meter.setLevel (recording ? bus->getRecordingLevel (busChannel) : bus->getChannelLevel (busChannel));
}

void StripFader::resized()
{
    // the fader and the meter each stand at their own place from MixerLayout (the slider centres its slot in
    // its width; the meter's scale comes first, then its bar). The two may overlap: the meter paints only its
    // slot and scale, and takes no mouse.
    fader.setBounds (faderX, faderY, faderWidth, faderHeight);
    meter.setBounds (meterX, meterY, LevelMeter::scaleWidth + meterWidth, meterHeight);
    readout.setBounds (readoutIn (getLocalBounds().removeFromBottom (readoutRoomHeight)));
}

//==============================================================================
StripName::StripName (StripChannel channel_) : channel (std::move (channel_))
{
    setRepaintsOnMouseActivity (true);
}

void StripName::refresh()
{
    name = "ch " + juce::String (channel.channelNumber + 1);
    repaint();
}

void StripName::paint (juce::Graphics& g)
{
    // the track's colour under the name, as the colour bar of a Pro Tools strip
    const auto colour = channel.track->getViewState().getColour();
    auto bounds = getLocalBounds();
    const auto bar = bounds.removeFromBottom (colourBarHeight);
    g.setColour (colour.withAlpha (0.8f));
    g.fillRect (bar);
    g.setColour (colour.withAlpha (0.18f));
    g.fillRect (bounds);

    g.setColour (findColour (audium::defaultTextColourId));
    g.setFont (juce::FontOptions (11.0f));
    AudiumLookAndFeel::drawTextWithMiddleEllipsis (g, name, bounds, juce::Justification::centred);
}

void StripName::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu())
        select (e.mods);
}

std::unique_ptr<juce::AccessibilityHandler> StripName::createAccessibilityHandler()
{
    return audium::accessibleControls::makeButton (*this, {
        [this] { return audium::rowNames::forChannel (*channel.track, channel.channelNumber); },
        [this] { select ({}); },
        {},
        [] { return TRANS ("Selects the channel"); },
        [this] { return channel.track->audioChannelContainer->getSelectedRows().contains (channel.channelNumber); } });
}

void StripName::select (const juce::ModifierKeys& mods)
{
    if (channel.channel() == nullptr)
        return;

    auto& track = *channel.track;
    const auto channelNumber = channel.channelNumber;
    if (! mods.isAnyModifierKeyDown())
        track.getSelectionManager()->deselectAll();

    auto rows = track.audioChannelContainer->getSelectedRows();
    if (mods.isCommandDown() && rows.contains (channelNumber))
        rows.removeRange ({ channelNumber, channelNumber + 1 });
    else
        rows.addRange ({ channelNumber, channelNumber + 1 });
    track.audioChannelContainer->setSelectedRows (rows);

    // updateAll, as a track header click: the click deselected the track, and the right panel's selected-track header follows that too
    channel.context.container().sendActionMessage (audium::updateAll);
}
