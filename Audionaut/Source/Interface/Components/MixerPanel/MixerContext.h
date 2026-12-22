//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include <algorithm>

#include "Engine/AudiumEngine.h"
#include "Engine/ActionMessages.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Effects/InsertChain.h"
#include "Engine/Effects/MixerPlanner.h"
#include "Engine/Undo/UndoableEdit.h"
#include "Engine/Undo/UndoableEffectParameterAction.h"
#include "Engine/Undo/UndoableContainerAction.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Engine/Project/ProjectFileStore.h"

/**
 * What the mixer's parts share: the engine and the mixer's services. Copied
 * into menu callbacks, so it holds nothing that a rebuilt mixer invalidates
 * (openEditor guards its target itself).
 */
struct MixerContext
{
    std::shared_ptr<audium::AudiumEngine> engine;

    /// Opens, or raises, the editor window of a slot; the title says where the slot sits ("Track 2 / ch 1 / EQ3").
    std::function<void (const audium::InsertChainAddress&, std::shared_ptr<audium::EffectSlot>, const juce::String& title)> openEditor;

    /// Closes the slot's editor window if it is open, opens it otherwise.
    std::function<void (const audium::InsertChainAddress&, std::shared_ptr<audium::EffectSlot>, const juce::String& title)> toggleEditor;

    audium::AudioTrackContainer& container() const { return *engine->getAudioTrackContainer(); }
    audium::MixerPlanner* planner() const { return container().getMixerPlanner(); }
    juce::UndoManager& undoManager() const { return *container().getUndoManager(); }

    /// An insert editor's window was moved, opened or closed by the user: saved with the project, though no edit.
    void editorWindowChanged() const
    {
        if (auto store = engine->getProjectFileStore())
            store->markViewChanged();
    }

    /// To call once a slider's onDragStart, onValueChange and onDragEnd are set. A drag, the wheel and a screen
    /// reader's change come between drag start and drag end, which make their undo step. The arrow keys change the
    /// value with neither, so no step stands for it: that change marks the project as having something to save.
    void markKeyChangesUnsaved (juce::Slider& slider) const
    {
        auto bracketed = std::make_shared<bool> (false);
        slider.onDragStart = [bracketed, start = std::move (slider.onDragStart)]
        {
            *bracketed = true;
            if (start != nullptr)
                start();
        };
        slider.onDragEnd = [bracketed, end = std::move (slider.onDragEnd)]
        {
            if (end != nullptr)
                end();
            *bracketed = false;
        };
        slider.onValueChange = [bracketed, engine = engine, change = std::move (slider.onValueChange)]
        {
            if (change != nullptr)
                change();
            if (! *bracketed)
                if (auto store = engine->getProjectFileStore())
                    store->markViewChanged();
        };
    }

    /// The chain an address names right now, nullptr once its owner is gone.
    audium::InsertChain* chain (const audium::InsertChainAddress& address) const { return address.resolve (container()); }

    static juce::PopupMenu::Options menuOptions (juce::Component* target = nullptr)
    {
        auto options = juce::PopupMenu::Options().withStandardItemHeight (AudiumLookAndFeel::popupMenuItemHeight);
        return target != nullptr ? options.withTargetComponent (target) : options;
    }
};

/**
 * The edits the mixer makes to an insert chain, each one undo step, each
 * resolving the chain by address when it runs (a menu callback may fire
 * after the chain's owner is gone), and the menus built from them.
 */
namespace InsertChainActions
{
    using audium::InsertChain;
    using audium::InsertChainAddress;

    inline bool edit (const MixerContext& ctx, const InsertChainAddress& address, const juce::String& name,
                      const std::function<bool (InsertChain&)>& mutate)
    {
        auto* chain = ctx.chain (address);
        if (chain == nullptr)
            return false;

        return audium::applyAsUndoableEdit (ctx.container(), [&] { return mutate (*chain); }, name, false);   // the views re-read on its broadcast
    }

    inline bool add (const MixerContext& ctx, const InsertChainAddress& address, const std::string& typeId, int at = -1)
    {
        return edit (ctx, address, "Add Insert", [&] (InsertChain& chain) { return chain.add (typeId, at) != nullptr; });
    }

    /// The title of a slot's editor window: the track or bus the chain belongs to, then the effect ("Track 2 / EQ3").
    inline juce::String editorTitle (const MixerContext& ctx, const InsertChainAddress& address, int index)
    {
        juce::String owner;
        if (address.kind == InsertChainAddress::Kind::master)
            owner = TRANS ("Main");
        else if (address.kind == InsertChainAddress::Kind::aux) {
            if (auto bus = ctx.container().getAuxBuses().get (address.id))
                owner = juce::String (bus->getName());
        }
        else if (auto track = ctx.container().getAudioTrack (address.id))
            owner = track->getAudioTrackName();

        juce::String effect;
        if (auto* chain = ctx.chain (address))
            if (auto slot = chain->getSlot (index))
                effect = slot->getEffect().getType().name;
        return owner + " / " + effect;
    }

    /// Adds at the end of the chain and opens the new slot's editor at once.
    inline bool addAndEdit (const MixerContext& ctx, const InsertChainAddress& address, const std::string& typeId)
    {
        if (! add (ctx, address, typeId))
            return false;
        auto* chain = ctx.chain (address);
        if (chain == nullptr || chain->size() == 0)
            return true;
        const auto index = chain->size() - 1;
        if (ctx.openEditor != nullptr)
            ctx.openEditor (address, chain->getSlot (index), editorTitle (ctx, address, index));
        return true;
    }

    inline bool remove (const MixerContext& ctx, const InsertChainAddress& address, int index)
    {
        return edit (ctx, address, "Remove Insert", [&] (InsertChain& chain) { return chain.remove (index); });
    }

    inline bool move (const MixerContext& ctx, const InsertChainAddress& address, int from, int to)
    {
        return edit (ctx, address, "Move Insert", [&] (InsertChain& chain) { return chain.move (from, to); });
    }

    /// Drops an element the chain keeps for a plugin this machine lacks (position among the chain's unresolved elements).
    inline bool removeUnresolved (const MixerContext& ctx, const InsertChainAddress& address, int position)
    {
        return edit (ctx, address, "Remove Missing Insert", [&] (InsertChain& chain) { return chain.removeUnresolved (position); });
    }

    inline bool setEnabled (const MixerContext& ctx, const InsertChainAddress& address, int index, bool enabled)
    {
        return edit (ctx, address, enabled ? "Enable Insert" : "Disable Insert",
                     [&] (InsertChain& chain) { return chain.setEnabled (index, enabled); });
    }

    inline bool replace (const MixerContext& ctx, const InsertChainAddress& address, int index, const std::string& typeId)
    {
        return edit (ctx, address, "Replace Insert", [&] (InsertChain& chain)
        {
            if (chain.getSlot (index) == nullptr)
                return false;
            audium::MixerPlanner::ScopedBatch planBatch (ctx.planner());   // one plan for the swap
            // the new one goes in ahead of the old, so a type that cannot be made leaves the chain as it was
            return chain.add (typeId, index) != nullptr && chain.remove (index + 1);
        });
    }

    /// The effect types in two sections, the built-in effects and below them the plugins. The built-ins are
    /// listed by name on the section's own level; the plugins get a submenu per manufacturer, one without a
    /// manufacturer going below the submenus. Submenus and names are in alphabetical order.
    inline juce::PopupMenu typesMenu (const MixerContext& ctx, std::function<void (const std::string& typeId)> onPick)
    {
        juce::PopupMenu menu;
        auto* planner = ctx.planner();
        if (planner == nullptr)
            return menu;

        const auto isBuiltIn = [] (const audium::EffectTypeInfo& type) { return type.id.rfind ("builtin:", 0) == 0; };
        const auto before = [] (const std::string& a, const std::string& b)
        {
            const auto order = juce::String::fromUTF8 (a.c_str()).compareNatural (juce::String::fromUTF8 (b.c_str()));
            return order != 0 ? order < 0 : a < b;
        };

        auto types = planner->getRegistry().getTypes();
        std::stable_sort (types.begin(), types.end(), [&] (const auto& a, const auto& b) { return before (a.name, b.name); });

        const auto addSection = [&] (const juce::String& title, bool builtIn)
        {
            std::vector<std::string> categories;   // none for the built-ins, which are listed flat
            bool any = false;
            for (const auto& type : types)
                if (isBuiltIn (type) == builtIn) {
                    any = true;
                    if (! builtIn && ! type.category.empty() && std::find (categories.begin(), categories.end(), type.category) == categories.end())
                        categories.push_back (type.category);
                }
            if (! any)
                return;
            std::sort (categories.begin(), categories.end(), before);

            menu.addSectionHeader (title);
            for (const auto& category : categories)
            {
                juce::PopupMenu submenu;
                for (const auto& type : types)
                    if (isBuiltIn (type) == builtIn && type.category == category)
                        submenu.addItem (juce::String::fromUTF8 (type.name.c_str()), [onPick, id = type.id] { onPick (id); });
                menu.addSubMenu (juce::String::fromUTF8 (category.c_str()), submenu);
            }
            for (const auto& type : types)
                if (isBuiltIn (type) == builtIn && (builtIn || type.category.empty()))
                    menu.addItem (juce::String::fromUTF8 (type.name.c_str()), [onPick, id = type.id] { onPick (id); });
        };

        addSection (TRANS ("Built-in"), true);
        addSection (TRANS ("Plugins"), false);
        return menu;
    }

    /// The menu of a slot's menu control: the effect types to put in the slot's place, then Remove at the bottom.
    inline juce::PopupMenu slotMenu (const MixerContext& ctx, const InsertChainAddress& address, int index)
    {
        juce::PopupMenu menu;
        const auto types = typesMenu (ctx, [ctx, address, index] (const std::string& id) { replace (ctx, address, index, id); });
        for (juce::PopupMenu::MenuItemIterator item (types); item.next();)
            menu.addItem (item.getItem());

        menu.addSeparator();
        menu.addItem (TRANS ("Remove"), [ctx, address, index] { remove (ctx, address, index); });
        return menu;
    }
}

/**
 * What a channel strip does to its bus channel, in the mixer and the arrangement
 * alike: the pan dial's set-up, the record arm with its rules (an input must be
 * there, the arming is one undo step, a running armed transport starts or stops
 * the take), and the input / output routing menu with its one-step route change.
 */
namespace ChannelActions
{
    inline bool audioInputAvailable (const std::shared_ptr<audium::AudiumEngine>& engine,
                                     const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber);
    inline void setRoutingChannel (const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber, bool isInput, int newChannel);

    /// Feeds the channel from another track (its channel, or a side of its stereo output), as one undo step.
    inline void setInputTrack (const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber, int sourceTrack, int sourceChannel)
    {
        audium::applyAsUndoableEdit(audioTrack->getAudioTrackContainer(), [&]
        {
            auto channel = audioTrack->getChannel (channelNumber);
            return channel != nullptr && channel->setInputTrack (sourceTrack, sourceChannel);
        },
        "Set channel routing", false);   // the strips re-read the route on its broadcast
    }

    /// What a track's channel, or a side of its stereo output, is called as an input: "L", "R", or the channel's number.
    inline juce::String trackInputChannelName (int sourceChannel)
    {
        if (sourceChannel == audium::AudioChannelData::trackOutputLeft)
            return "L";
        if (sourceChannel == audium::AudioChannelData::trackOutputRight)
            return "R";
        return juce::String (sourceChannel + 1);
    }

    /// The track input of a channel as its strip shows it, "Drums L"; empty when the source is not there.
    inline juce::String trackInputName (const audium::AudioTrackContainer& container, const audium::AudioChannelData& data)
    {
        const auto source = container.getAudioTrack (data.inputTrack);
        if (source == nullptr)
            return {};
        return source->getAudioTrackName() + " " + trackInputChannelName (data.inputTrackChannel);
    }

    inline void setRoutingChannel (const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber, bool isInput, int newChannel)
    {
        audium::applyAsUndoableEdit(audioTrack->getAudioTrackContainer(), [&]
        {
            auto channel = audioTrack->getChannel (channelNumber);
            if (channel == nullptr)
                return false;
            if (isInput)
                channel->setInputChannel(newChannel);
            else
                channel->setOutputChannel(newChannel);
            return true;
        },
        "Set channel routing", false);   // the strips re-read the route on its broadcast
    }

    inline juce::PopupMenu routingMenu (const std::shared_ptr<audium::AudiumEngine>& engine,
                                                   const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber, bool input)
    {
        const auto channelData = audioTrack->getChannelData (channelNumber);
        const auto selected = input ? channelData.inputChannel : channelData.outputChannel;

        StringArray names;
        if (auto* device = engine->getAudioDeviceManager()->getCurrentAudioDevice())
            names = input ? device->getInputChannelNames() : device->getOutputChannelNames();

        const auto pick = [audioTrack, channelNumber, input] (int route)
        {
            return [audioTrack, channelNumber, input, route] { setRoutingChannel (audioTrack, channelNumber, input, route); };
        };

        // a track as the input takes the place of the hardware input: none of those is ticked then
        const auto fromTrack = input && channelData.hasTrackInput();

        PopupMenu menu;
        menu.addItem (input ? TRANS("Default (input ") + String (channelNumber + 1) + ")" : TRANS("Main Bus"), true, ! fromTrack && selected == -1, pick (-1));
        if (! input)
            menu.addItem (TRANS("Internal Only"), true, selected == audium::AudioChannelData::internalOnly, pick (audium::AudioChannelData::internalOnly));
        for (auto i = 0; i < names.size(); ++i) {
            const auto name = names[i].trim();
            menu.addItem (name.isNotEmpty() ? name : String (i + 1), true, ! fromTrack && selected == i, pick (i));
        }
        if (! fromTrack && selected >= names.size())
            menu.addItem ((input ? TRANS("Input ") : TRANS("Output ")) + String (selected + 1) + TRANS(" (not available)"), false, true, nullptr);

        if (input) {
            // the other tracks: a side of the stereo output, or one channel.
            // A track this one feeds would close a loop and cannot be taken
            auto& container = audioTrack->getAudioTrackContainer();
            const auto ownId = audioTrack->getId();
            PopupMenu tracks;

            for (auto t = 0; t < static_cast<int> (container.getAudioTracks().size()); ++t) {
                const auto source = container.getAudioTrack (t);
                if (t == ownId || source == nullptr || source->getNumAudioTrackChannels() == 0)
                    continue;

                const auto isSource = fromTrack && channelData.inputTrack == t;
                const auto item = [&] (const String& text, int sourceChannel)
                {
                    return PopupMenu::Item (text)
                        .setTicked (isSource && channelData.inputTrackChannel == sourceChannel)
                        .setAction ([audioTrack, channelNumber, t, sourceChannel] { setInputTrack (audioTrack, channelNumber, t, sourceChannel); });
                };

                PopupMenu sides;
                sides.addItem (item (TRANS("Left"), audium::AudioChannelData::trackOutputLeft));
                sides.addItem (item (TRANS("Right"), audium::AudioChannelData::trackOutputRight));
                sides.addSeparator();
                for (auto c = 0; c < source->getNumAudioTrackChannels(); ++c)
                    sides.addItem (item (TRANS("Channel ") + String (c + 1), c));

                tracks.addSubMenu (source->getAudioTrackName(), sides, ! container.wouldCreateInputCycle (ownId, t), nullptr, isSource);
            }

            if (tracks.getNumItems() > 0) {
                menu.addSeparator();
                menu.addSubMenu (TRANS("Tracks"), tracks, true, nullptr, fromTrack);
            }
        }

        return menu;
    }

    inline void configurePanSlider (juce::Slider* slider)
    {
        slider->setSliderStyle(juce::Slider::LinearBar);
        slider->setColour(Slider::textBoxTextColourId, juce::Colours::white);
        slider->setColour(Slider::trackColourId, juce::Colours::grey.withAlpha(0.5f));

        slider->setDoubleClickReturnValue(true, 0.0);

        slider->setNormalisableRange(NormalisableRange<double>(-1.0, 1.0));

        slider->textFromValueFunction = [](auto val) {
            auto intVal = static_cast<int>(val * 50.0);
            if (intVal == 0) {
                return String("C");
            }
            else if (intVal < 0) {
                return String(abs(intVal)) + String(" L");
            }
            else if (intVal > 0) {
                return String(intVal) + String(" R");
            }
            return String("");
        };
        slider->updateText();
    }

    inline bool audioInputAvailable (const std::shared_ptr<audium::AudiumEngine>& engine,
                                                const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber)
    {
        auto channelData = audioTrack->getChannelData(channelNumber);
        if (channelData.hasTrackInput())
            return true;   // a track is there whatever the device

        auto currentDevice = engine->getAudioDeviceManager()->getCurrentAudioDevice();
        if (currentDevice == nullptr)
            return false;

        auto effectiveInput = channelData.inputChannel >= 0 ? channelData.inputChannel : channelNumber;

        return effectiveInput < currentDevice->getActiveInputChannels().countNumberOfSetBits();
    }

    /** Arms or disarms a channel for recording, or with @p allChannels every
        channel of its track, as one undo step. */
    inline void setRecordEnabled (const std::shared_ptr<audium::AudiumEngine>& engine,
                                             const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber, bool bEnabled,
                                             bool allChannels)
    {
        auto& container = *engine->getAudioTrackContainer();
        auto stepRecorded = false;

        if (audioInputAvailable(engine, audioTrack, channelNumber)) {

            // Undo: store old state
            auto action = bEnabled ? std::make_unique<audium::UndoableContainerAction>(container, false) : nullptr;

            if (allChannels)
                audioTrack->setRecordEnabled(-1, bEnabled);
            else
                audioTrack->setRecordEnabled(channelNumber, bEnabled);

            auto scheduler = engine->getPlayListScheduler();

            // start recording on the fly ?
            if (scheduler->isPlaying() &&
                scheduler->isRecordingArmed()) {

                if (bEnabled)
                    scheduler->startRecording(channelNumber + audioTrack->getChannelOffset());
                else
                    scheduler->stopRecording(channelNumber + audioTrack->getChannelOffset());
            }

            // Undo: store new state; applying it tells the views
            if (action != nullptr) {
                action->storeNewState();
                container.getUndoManager()->perform(action.release(), "Record");
                container.getUndoManager()->beginNewTransaction();
                stepRecorded = true;
            }
        }
        else {
            if (bEnabled) {
                juce::NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                                            "No audio input available at this channel.",
                                                            "Please check: Settings ... -> Audio Device Settings");
            }
        }

        // a disarm records no step and a refused arm changed nothing, so no broadcast came from the container:
        // the arrangement's channel strip and the mixer strip both show the arm, and the one not clicked (or a
        // button the engine refused) re-reads the channel's state here
        if (! stepRecorded)
            container.sendActionMessage (audium::updateChannelsAction);
    }

    /** The record button of a channel: Shift arms every channel of the track. */
    inline void setRecordEnabled (const std::shared_ptr<audium::AudiumEngine>& engine,
                                             const std::shared_ptr<audium::AudioTrack>& audioTrack, int channelNumber, bool bEnabled)
    {
        setRecordEnabled (engine, audioTrack, channelNumber, bEnabled, ModifierKeys::currentModifiers.isShiftDown());
    }

    /** The keyboard's way to the record buttons: arms the channels of the
        selected tracks, or disarms them when one of them is armed already.
        All the tracks are one undo step. Each channel is asked for its own
        input, and one without is left unarmed; when no channel has one, a
        single warning says so. @p inputAvailable stands in for the audio
        device in the tests, which have none. */
    inline void toggleRecordEnabledOfSelectedTracks (const std::shared_ptr<audium::AudiumEngine>& engine,
                                                     std::function<bool (const std::shared_ptr<audium::AudioTrack>&, int)> inputAvailable = {})
    {
        if (inputAvailable == nullptr)
            inputAvailable = [&engine] (const std::shared_ptr<audium::AudioTrack>& track, int channelNumber)
            {
                return audioInputAvailable (engine, track, channelNumber);
            };

        std::vector<std::shared_ptr<audium::AudioTrack>> selected;

        for (auto& track : engine->getAudioTrackContainer()->getAudioTracks())
            if (track->isSelected())
                selected.push_back (track);

        if (selected.empty())
            return;

        const auto arm = std::none_of (selected.begin(), selected.end(),
                                       [] (const auto& track) { return track->isRecordEnabled(); });

        auto& container = *engine->getAudioTrackContainer();
        auto scheduler = engine->getPlayListScheduler();
        const auto onTheFly = scheduler->isPlaying() && scheduler->isRecordingArmed();

        // Undo: store old state. As with the record button, a disarm is no step.
        auto action = arm ? std::make_unique<audium::UndoableContainerAction> (container, false) : nullptr;
        auto changed = 0;

        for (auto& track : selected)
            for (int channelNumber = 0; channelNumber < track->getNumAudioTrackChannels(); ++channelNumber) {
                if (track->isRecordEnabled (channelNumber) == arm || (arm && ! inputAvailable (track, channelNumber)))
                    continue;

                track->setRecordEnabled (channelNumber, arm);
                ++changed;

                // start or end the take on the fly, channel by channel
                if (onTheFly) {
                    if (arm)
                        scheduler->startRecording (channelNumber + track->getChannelOffset());
                    else
                        scheduler->stopRecording (channelNumber + track->getChannelOffset());
                }
            }

        if (action != nullptr && changed > 0) {
            // Undo: store new state; applying it tells the views
            action->storeNewState();
            container.getUndoManager()->perform (action.release(), "Record");
            container.getUndoManager()->beginNewTransaction();
            return;
        }

        if (arm)
            juce::NativeMessageBox::showMessageBoxAsync (MessageBoxIconType::WarningIcon,
                                                         "No audio input available at these channels.",
                                                         "Please check: Settings ... -> Audio Device Settings");

        // no step, so no broadcast came from the container: the strips re-read the channels' state here
        container.sendActionMessage (audium::updateChannelsAction);
    }
}
