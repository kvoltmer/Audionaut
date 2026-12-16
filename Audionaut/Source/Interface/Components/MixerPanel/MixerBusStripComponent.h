//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Interface/Components/MixerPanel/MixerContext.h"
#include "Interface/Components/MixerPanel/MixerLayout.h"
#include "Interface/Components/MixerPanel/InsertSlotListComponent.h"
#include "Interface/Components/MixerPanel/MixerStripElements.h"
#include "Interface/Controls/LevelMeter.h"
#include "Interface/Controls/UndoableSliderEdit.h"
#include "Engine/Effects/AuxBus.h"
#include "Engine/Undo/UndoableSendAction.h"

/**
 * One return strip: an aux bus, or the master. It stands under its group's
 * band and is stacked like a track group with one channel strip, so the
 * faders line up across the mixer: nothing where a channel has its I/O, the
 * bus's inserts where the track group has its insert list, nothing where a
 * channel has its sends (a return has none), pan (the master's is its balance),
 * solo (an aux only) and mute, the fader on the console taper with a stereo meter beside it, the level readout, and
 * the name bar: the aux's name, double-click to rename, right-click for
 * Rename / Remove; the master's reads "Main".
 *
 * Undo: a fader or pan drag is one step from the values before to the values
 * after, and so is a run of arrow keys on either (UndoableSliderEdit); solo and mute one step each (UndoableAuxAction for an aux,
 * UndoableMasterAction for the master); rename and remove are container
 * edits.
 */
class MixerBusStripComponent : public juce::Component
{
public:
    static constexpr int masterBus = -1;

    /// @param auxId the aux bus's id, or masterBus
    MixerBusStripComponent (MixerContext context, int auxId);
    ~MixerBusStripComponent() override;

    int getAuxId() const noexcept { return auxId; }
    bool isMaster() const noexcept { return auxId == masterBus; }

    /// The colour of an aux bus's band and name bar, or the master's (masterBus).
    static juce::Colour busColour (int auxId) noexcept;

    /// How far each section is open (MixerLayout::Shown); a hidden one leaves its room empty, as in the channel strips.
    void setShown (const MixerLayout::Shown& shown);

    /// Re-reads the bus: name, values, inserts.
    void refresh();

    /// The meter, on the mixer's timer.
    void refreshLive();

    void resized() override;
    void paint (juce::Graphics& g) override;

private:
    class NameBar;

    std::shared_ptr<audium::AuxBus> bus() const;   ///< the aux bus, nullptr for the master or once it is gone
    audium::InsertChainAddress address() const;
    juce::String busName() const;

    void beginValueEdit();
    void endValueEdit (const juce::String& transactionName);
    void rename (const juce::String& newName);
    void showNameMenu();

    MixerContext context;
    const int auxId;
    MixerLayout::Shown shown = MixerLayout::Shown::of (MixerLayout::allSections);
    int stripTop = 0;   ///< where the strip's dark plate begins, under the inserts

    std::unique_ptr<InsertSlotListComponent> inserts;
    MixerLayout::SectionRoom insertsRoom;
    juce::Slider pan;
    MixerLayout::SectionRoom panRoom;       ///< the "Pan" caption and the dial
    juce::TextButton solo { "S" }, mute { "M" };
    MixerLayout::SectionRoom buttonsRoom;   ///< solo over mute, with their shadows
    juce::Slider fader;
    StripLevelReadout readout { fader };
    LevelMeter meterLeft { true, false }, meterRight { true, false };
    std::unique_ptr<NameBar> name;

    audium::UndoableAuxAction::Values auxValuesAtEditStart;        ///< an aux's values when a drag or click began
    audium::UndoableMasterAction::Values masterValuesAtEditStart;   ///< the master's

    audium::UndoableSliderEdit panEdit, faderEdit;   ///< last: an open step is recorded before the rest goes

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixerBusStripComponent)
};
