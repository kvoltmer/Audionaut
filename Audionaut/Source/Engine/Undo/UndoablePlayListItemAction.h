//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Engine/ActionMessages.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Group/ResourceGroup.h"

namespace audium
{

/**
 * @struct UndoablePlayListItemAction
 * @brief Undo step for a clip edit: position, trim (region window), speed,
 *        stretch mode, clip gain and fades of the affected clips.
 *
 * Snapshots only the timeline state of the affected `PlayListItem`s instead
 * of the whole track container. The container snapshot's replay re-read
 * every clip from JSON, and `PlayListItem::readFromJson` calls `init()`,
 * which tears down and recreates each clip's voice sources (including a
 * Rubber Band stretcher per clip) - a DSP spike on every clip drop, with
 * playing clips restarting. Applying this step only writes the stored
 * values back through the item's setters and re-sorts its playlist, so the
 * playback chain is untouched.
 *
 * A trim that starts on a clip sharing its region with other clips first
 * gives the clip a private copy (PlayListContainer::detachSharedRegion),
 * so a step's region can differ between its two states. The new state's
 * region is then the copy this step created: undo points the clip back and
 * takes the copy out of the region list, redo puts it back.
 *
 * Regions are held weakly too, except such a copy: while it is out of the
 * region list only this step keeps it alive. A strong reference to any
 * other region would close a cycle for the steps a PlayListItem holds
 * itself (item -> step -> region -> track -> playlist -> item) and leak them.
 *
 * Items are held weakly, and only as long as nothing has read the project
 * anew: a container step (track added or removed, a region dropped on the
 * play list) replays the project, which replaces the clip and region
 * objects or hands the ones it keeps the state of others. The step notices
 * by the container's read count and then finds its clips where they sit in
 * the project - track and play list index, region by track, resource group
 * and index - as they did when it last ran. Undo history is linear, so by
 * the time a step's turn comes the project is back in the state the step
 * left it in, and those places hold the same clips again.
 */
struct UndoablePlayListItemAction final : public juce::UndoableAction
{
    /** The per-clip state a drag can change. */
    struct State
    {
        double positionClocks = 0.0;
        std::weak_ptr<AudioRegion> region;
        juce::Range<double> regionClocks;
        double speedRatio = 1.0;
        bool tempoLocked = false;
        double clipTempo = 0.0;
        StretchMode stretchMode = StretchMode::RePitch;
        // gain per channel, fades, curves - the item's own JSON form, so the
        // snapshot needs no access to ClipDynamics' internals
        json dynamics;

        bool operator== (const State& other) const
        {
            return positionClocks == other.positionClocks
                && sameRegion (region, other.region)
                && regionClocks == other.regionClocks
                && speedRatio == other.speedRatio
                && tempoLocked == other.tempoLocked
                && clipTempo == other.clipTempo
                && stretchMode == other.stretchMode
                && dynamics == other.dynamics;
        }
    };

    static bool sameRegion (const std::weak_ptr<AudioRegion>& a, const std::weak_ptr<AudioRegion>& b)
    {
        return ! a.owner_before (b) && ! b.owner_before (a);
    }

    UndoablePlayListItemAction (AudioTrackContainer& container_,
                                const std::vector<std::shared_ptr<PlayListItem>>& items)
        : container (container_),
          readCount (container_.getReadCount())
    {
        for (auto& item : items)
        {
            if (item == nullptr)
                continue;

            Entry entry { item, capture (*item), capture (*item) };
            entry.address[0] = entry.address[1] = addressOf (*item);
            entry.oldRegionAddress = addressOf (item->getRegion());
            entries.push_back (std::move (entry));
        }
    }

    /** Captures the items' current state as the state perform() applies. */
    void storeNewState()
    {
        for (auto& entry : entries)
        {
            if (auto item = entry.item.lock())
            {
                entry.newState = capture (*item);
                entry.createdRegion = sameRegion (entry.oldState.region, entry.newState.region)
                                          ? nullptr : entry.newState.region.lock();
                entry.createsRegion = entry.createdRegion != nullptr;
            }
        }
    }

    /** True when nothing changed between the two stored states. */
    bool isNoOp() const noexcept
    {
        return std::all_of (entries.begin(), entries.end(),
                            [] (const Entry& e) { return e.oldState == e.newState; });
    }

    bool perform() override
    {
        return apply (true);
    }

    bool undo() override
    {
        return apply (false);
    }

    int getSizeInUnits() override
    {
        return juce::jmax (1, (int) entries.size());
    }

    static State capture (const PlayListItem& item)
    {
        State state { item.getAbsolutePosition (audium::clocks),
                      item.getRegion(),
                      item.getRegionData (audium::clocks),
                      item.getSpeedRatio(),
                      item.isTempoLocked(),
                      item.getClipTempo(),
                      item.getStretchMode(),
                      json::object() };
        item.getDynamics().writeToJson (state.dynamics);
        return state;
    }

private:
    /** Where a clip sits in the project. */
    struct ItemAddress
    {
        int track = -1;
        int item = -1;
    };

    /** Where a region sits in the project. */
    struct RegionAddress
    {
        int track = -1;
        int resourceGroup = -1;
        int region = -1;
    };

    struct Entry
    {
        std::weak_ptr<PlayListItem> item;
        State oldState;
        State newState;
        // the region copy this step created (see the class comment), if any
        std::shared_ptr<AudioRegion> createdRegion;
        bool createsRegion = false;
        // the clip's place while the old [0] and the new [1] state hold: a
        // move can change its play list index
        ItemAddress address[2];
        // the region of the old state; a copy this step creates comes
        // after it in the region list, so its place holds in both states
        RegionAddress oldRegionAddress;
    };

    static ItemAddress addressOf (const PlayListItem& item)
    {
        const auto region = item.getRegion();
        const auto track = region != nullptr ? region->getAudioTrack() : nullptr;
        return { track != nullptr ? track->getId() : -1, item.getId() };
    }

    static RegionAddress addressOf (const std::shared_ptr<AudioRegion>& region)
    {
        if (region == nullptr)
            return {};

        const auto resourceGroup = region->getResourceGroup();
        const auto regions = resourceGroup->getAudioRegionContainer();
        return { region->getAudioTrack()->getId(),
                 resourceGroup->getId(),
                 regions->containsAudioRegion (region.get()) ? regions->getRegionId (region) : -1 };
    }

    std::shared_ptr<PlayListItem> itemAt (const ItemAddress& address) const
    {
        if (auto track = container.getAudioTrack (address.track))
            return track->getPlayListContainer()->getPlayListItem (address.item);
        return nullptr;
    }

    std::shared_ptr<AudioRegion> regionAt (const RegionAddress& address) const
    {
        if (auto track = container.getAudioTrack (address.track))
        {
            const auto resourceGroups = track->getResourceGroups();
            if (address.resourceGroup >= 0 && address.resourceGroup < static_cast<int> (resourceGroups.size()))
                return resourceGroups[static_cast<size_t> (address.resourceGroup)]
                           ->getAudioRegionContainer()->getRegion (address.region);
        }
        return nullptr;
    }

    static void restore (PlayListItem& item, const State& state, std::shared_ptr<AudioRegion> region)
    {
        // order matters (see PlayListItem::copySpeedFrom): the plain ratio
        // only takes while the clip is unlocked
        item.setTempoLocked (false);
        item.setSpeedRatio (state.speedRatio);
        item.setClipTempo (state.clipTempo);
        item.setTempoLocked (state.tempoLocked);
        item.setStretchMode (state.stretchMode);

        auto dynamics = state.dynamics;   // readFromJson wants it mutable
        item.getDynamics().readFromJson (dynamics);

        item.setRegion (region);
        item.setRegionData (state.regionClocks, audium::clocks);
        item.setAbsolutePosition (state.positionClocks, audium::clocks);
    }

    bool apply (bool toNewState)
    {
        // a read of the project since this step last ran: the objects it
        // holds are gone or stand for other clips, their places still hold
        // (see the class comment)
        const auto replaced = container.getReadCount() != readCount;

        std::vector<std::shared_ptr<PlayListItem>> items;
        std::vector<std::shared_ptr<AudioRegion>> regions;          // of the state to apply
        std::vector<std::shared_ptr<AudioRegion>> regionsBefore;    // of the state that holds now
        items.reserve (entries.size());
        regions.reserve (entries.size());
        regionsBefore.reserve (entries.size());

        // resolve everything first: a clip or region that cannot be found
        // means the project is not in the state this step left it in, and
        // a half-applied step would be worse than none
        for (auto& entry : entries)
        {
            auto item = replaced ? itemAt (entry.address[toNewState ? 0 : 1]) : entry.item.lock();
            if (item == nullptr || item->getRegion() == nullptr)
                return false;

            std::shared_ptr<AudioRegion> region;
            if (toNewState && entry.createdRegion != nullptr)
                region = entry.createdRegion;
            else if (! replaced)
                region = (toNewState ? entry.newState.region : entry.oldState.region).lock();
            else if (entry.createsRegion)
                region = regionAt (entry.oldRegionAddress);
            else
                region = item->getRegion();     // only a copy changes a clip's region

            if (region == nullptr)
                return false;

            regionsBefore.push_back (item->getRegion());
            items.push_back (item);
            regions.push_back (region);
        }

        for (size_t i = 0; i < entries.size(); ++i)
        {
            auto& entry = entries[i];
            if (! entry.createsRegion)
                continue;

            if (! toNewState)
            {
                // the copy as the project holds it now; it leaves the
                // region list below and comes back with the new state
                if (replaced)
                    entry.createdRegion = regionsBefore[i];
                continue;
            }

            // a region copy made by this step joins the region list with
            // the new state. Taken out by an undo, it is no part of what a
            // rebuild replaces: a copy left over from tracks that are gone
            // lends its data to a new one in the tracks there are now.
            auto resourceGroup = regionsBefore[i]->getResourceGroup();
            auto regionContainer = resourceGroup->getAudioRegionContainer();
            if (entry.createdRegion->getResourceGroup() != resourceGroup)
            {
                auto copy = regionContainer->createRegion (regionsBefore[i]->getAudioTrack(), resourceGroup);
                const auto regionId = copy->data.region_id;
                copy->data = entry.createdRegion->data;
                copy->data.region_id = regionId;
                entry.createdRegion = copy;
            }
            regionContainer->addAudioRegion (entry.createdRegion);
            regions[i] = entry.createdRegion;
        }

        std::vector<PlayListContainer*> playLists;
        for (size_t i = 0; i < entries.size(); ++i)
        {
            restore (*items[i], toNewState ? entries[i].newState : entries[i].oldState, regions[i]);

            auto* playList = &items[i]->getPlayListContainer();
            if (std::find (playLists.begin(), playLists.end(), playList) == playLists.end())
                playLists.push_back (playList);
        }

        // a move can change the order the scheduler walks
        for (auto* playList : playLists)
            playList->sortByPosition();

        // only now is the copy unused by every clip
        auto regionsChanged = false;
        for (auto& entry : entries)
        {
            if (entry.createdRegion == nullptr)
                continue;

            if (! toNewState)
                entry.createdRegion->getResourceGroup()->getAudioRegionContainer()
                    ->deleteAudioRegion (entry.createdRegion);
            regionsChanged = true;
        }

        // what the step holds follows what it found, for its next turn.
        // After a read the project was in the state this step leaves
        // (history is linear), so the regions the clips had are those of
        // the other state. On its first run the step finds the clips
        // already changed, and what it holds is right as it is.
        for (size_t i = 0; i < entries.size(); ++i)
        {
            auto& entry = entries[i];
            if (replaced)
            {
                entry.item = items[i];
                entry.oldState.region = toNewState ? regionsBefore[i] : regions[i];
                entry.newState.region = toNewState ? regions[i] : regionsBefore[i];
            }
            entry.address[toNewState ? 1 : 0] = addressOf (*items[i]);
            entry.oldRegionAddress = addressOf (entry.oldState.region.lock());
        }
        readCount = container.getReadCount();

        if (regionsChanged)
            container.sendActionMessage (updateRightPanelAction);

        container.sendActionMessage (updateArrangementAction);

        // the audio thread plays a committed clip snapshot, not the items:
        // the change message makes the scheduler republish it (see
        // PlayListScheduler::changeListenerCallback), and a playing voice
        // whose clip moved is stopped and rescheduled on the next block
        container.sendChangeMessage();
        return true;
    }

    AudioTrackContainer& container;
    std::vector<Entry> entries;
    // the container's read count when the step last saw its clips
    int readCount = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UndoablePlayListItemAction)
};

} // namespace audium
