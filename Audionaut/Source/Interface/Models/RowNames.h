//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "Engine/Group/AudioTrack.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Region/AudioRegion.h"
#include "Interface/Models/PlayListRows.h"

/**
    What a screen reader says for a row of the lists: the track, channel,
    region or clip the row shows, in place of "Row 1", "Row 2".

    The list models hand these out through getNameForRow().
*/
namespace audium::rowNames
{

inline juce::String seconds (double value)
{
    return juce::String (value, 2) + " " + TRANS ("seconds");
}

inline juce::String forTrack (const AudioTrack& track)
{
    return track.getAudioTrackName();
}

/// @p channelRow counts from 0, the name from 1.
inline juce::String forChannel (const AudioTrack& track, int channelRow)
{
    return track.getAudioTrackName() + ", " + TRANS ("channel") + " " + juce::String (channelRow + 1);
}

/// Name, start and length, as the region list's columns show them.
inline juce::String forRegion (const AudioRegion& region)
{
    const auto range = region.getRegionData (audium::seconds);

    return region.getName()
         + ", " + TRANS ("start") + " " + seconds (range.getStart())
         + ", " + TRANS ("length") + " " + seconds (range.getLength());
}

/// A clip with its place on the timeline, or the gap in front of one.
inline juce::String forPlayListRow (const PlayListContainer& playList, const PlayListRow& row)
{
    const auto item = playList.getPlayListItem (row.itemIndex);
    if (item == nullptr)
        return {};

    const auto region = item->getRegion();
    const auto clipName = region != nullptr ? region->getName() : juce::String();

    if (row.isGap)
        return TRANS ("Gap before") + " " + clipName;

    return clipName
         + ", " + TRANS ("at") + " " + seconds (item->getAbsolutePosition (audium::seconds))
         + ", " + TRANS ("length") + " " + seconds (item->getDurationTime (audium::seconds));
}

} // namespace audium::rowNames
