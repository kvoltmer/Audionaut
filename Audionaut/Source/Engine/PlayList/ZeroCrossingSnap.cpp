//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "ZeroCrossingSnap.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

#include <JuceHeader.h>

#include "Engine/ActionMessages.h"
#include "Engine/Group/AudioRegionAdapter.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/TimeContext.h"
#include "Engine/Undo/UndoablePlayListItemAction.h"

namespace audium {

std::optional<int> ZeroCrossing::findBestCut(const std::vector<std::vector<float>>& channels, int centre, int halfWindow)
{
    if (channels.empty())
        return {};

    const auto numCandidates = static_cast<int>(channels.front().size()) - 1;
    if (numCandidates <= 0)
        return {};

    const auto fullDistance = static_cast<float>(std::max(1, halfWindow));
    std::vector<float> ratings(static_cast<size_t>(numCandidates), 0.0f);

    for (const auto& samples : channels) {
        jassert(static_cast<int>(samples.size()) == numCandidates + 1);

        for (auto i = 0; i < numCandidates; ++i) {
            const auto previous = samples[static_cast<size_t>(i)];
            const auto current = samples[static_cast<size_t>(i) + 1];

            auto rating = std::abs(current);
            if (previous * current > 0.0f)
                rating += sameSignPenalty;
            else if (previous > 0.0f)
                rating += downwardPenalty;

            rating += distancePenalty * static_cast<float>(std::abs(i - centre)) / fullDistance;
            ratings[static_cast<size_t>(i)] += rating;
        }
    }

    // the first of equally good cuts wins
    const auto best = std::min_element(ratings.begin(), ratings.end());
    const auto limit = channels.size() == 1 ? maxRatingOneChannel
                                            : maxRatingPerChannel * static_cast<float>(channels.size());
    if (*best > limit)
        return {};

    return static_cast<int>(std::distance(ratings.begin(), best));
}

namespace {

/// One file channel sounding at an edge, and how to read it.
struct EdgeSource {
    std::shared_ptr<juce::AudioFormatReader> reader;
    int channel = 0;

    /// The position in the file, in seconds, that the edge is at.
    double edgeSeconds = 0.0;

    /// The file samples that sound; outside them the source is silent.
    juce::Range<juce::int64> audible;
};

/// True when the clip plays its source sample by sample: not stretched,
/// not tempo-locked. What a stretched clip plays at an edge is the
/// stretcher's output, not the source sample a search would look at.
bool playsAtSourceSpeed(const PlayListItem& item)
{
    return ! item.isTempoLocked() && item.getSpeedRatio() == 1.0;
}

/// True when every file of the clip can be read: none recording or missing.
bool isReadable(const PlayListItem& item)
{
    const auto region = item.getRegion();
    if (region == nullptr)
        return false;

    const auto resources = region->getAudioResources();
    return ! resources.empty()
        && std::all_of(resources.begin(), resources.end(),
                       [] (const auto& resource) { return resource->audioFormatReader != nullptr; });
}

/// Hands out a reader this thread may use for a resource. A memory-mapped
/// reader is stateless per read and shared with the voices; a decoder keeps
/// a position, so a file that is not mapped gets a decoder of its own here
/// (one per file), as a voice opens one for itself.
class Readers
{
public:
    std::shared_ptr<juce::AudioFormatReader> readerFor(const AudioResource& resource)
    {
        auto reader = resource.audioFormatReader;
        if (reader == nullptr || dynamic_cast<const juce::MemoryMappedAudioFormatReader*>(reader.get()) != nullptr)
            return reader;

        auto& decoder = decoders[reader.get()];
        if (decoder == nullptr)
            decoder = AudioResourceContainer::openStreamingReader(*resource.getContainer().getAudioFormatManager(),
                                                                  resource.getUrl());
        return decoder;
    }

private:
    std::map<juce::AudioFormatReader*, std::shared_ptr<juce::AudioFormatReader>> decoders;
};

/// Adds the file channels of a clip to @p sources, with @p edgeSeconds the
/// position in its files the edge is at. With @p wholeFile the files sound
/// beyond the clip's window too (an edge of the clip itself may move out
/// into them); without, only the window does. False when a file cannot be
/// read.
bool addSources(std::vector<EdgeSource>& sources, Readers& readers, const PlayListItem& item,
                double edgeSeconds, bool wholeFile)
{
    const auto window = item.getRegionData(audium::seconds);

    for (const auto& resource : item.getRegion()->getAudioResources()) {
        auto reader = readers.readerFor(*resource);
        if (reader == nullptr)
            return false;

        const auto rate = reader->sampleRate;
        const auto audible = wholeFile ? juce::Range<juce::int64>(0, reader->lengthInSamples)
                                       : juce::Range<juce::int64>(std::llround(window.getStart() * rate),
                                                                  std::llround(window.getEnd() * rate));

        sources.push_back({ reader, resource->getChannelMapping().getSourceChannel(), edgeSeconds, audible });
    }

    return true;
}

/// Reads the samples at @p indices (ascending) of a source. A sample that
/// does not sound is silence, as it is in playback.
std::vector<float> readSamples(const EdgeSource& source, const std::vector<juce::int64>& indices)
{
    std::vector<float> samples(indices.size(), 0.0f);

    auto& reader = *source.reader;
    const auto audible = source.audible.getIntersectionWith({ 0, reader.lengthInSamples });
    const auto first = std::max(indices.front(), audible.getStart());
    const auto end = std::min(indices.back() + 1, audible.getEnd());
    const auto numChannels = static_cast<int>(reader.numChannels);

    if (end <= first || source.channel < 0 || source.channel >= numChannels)
        return samples;

    juce::AudioBuffer<float> buffer(numChannels, static_cast<int>(end - first));
    if (! reader.read(&buffer, 0, buffer.getNumSamples(), first, true, true))
        return samples;

    for (size_t i = 0; i < indices.size(); ++i)
        if (indices[i] >= first && indices[i] < end)
            samples[i] = buffer.getSample(source.channel, static_cast<int>(indices[i] - first));

    return samples;
}

/// Half the search window, in samples of the candidate grid.
int halfWindowAt(double gridRate)
{
    return std::max(1, static_cast<int>(ZeroCrossing::windowSeconds * gridRate / 2.0));
}

/// How far the edge is to move for the best cut near it, in samples of
/// @p gridRate, or nothing when it is to stay. Candidates are the offsets
/// in [minOffset, maxOffset] around the edge, at most half a window away.
/// A file at a lower rate than the grid is looked at at the sample each
/// candidate rounds to, which is the sample a cut there makes it start
/// from.
std::optional<int> bestOffset(const std::vector<EdgeSource>& sources, double gridRate, int minOffset, int maxOffset)
{
    const auto halfWindow = halfWindowAt(gridRate);
    const auto first = std::max(-halfWindow, minOffset);
    const auto last = std::min(halfWindow - 1, maxOffset);

    if (sources.empty() || first > 0 || last < 0)
        return {};

    std::vector<std::vector<float>> channels;
    for (const auto& source : sources) {
        // the sample before the first candidate, then one per candidate
        std::vector<juce::int64> indices;
        for (auto offset = first - 1; offset <= last; ++offset)
            indices.push_back(std::llround((source.edgeSeconds + offset / gridRate) * source.reader->sampleRate));

        channels.push_back(readSamples(source, indices));
    }

    const auto best = ZeroCrossing::findBestCut(channels, -first, halfWindow);
    if (! best.has_value() || *best == -first)
        return {};

    return first + *best;
}

/// The position, in seconds of source time, of the best cut near the edge
/// of a clip at @p edge, or nothing when the edge is to stay. The result
/// lies on the sample grid of @p gridRate, not before sample
/// @p firstCandidate (or the edge itself, when that is earlier still) and
/// not after sample @p lastCandidate.
std::optional<double> snappedClipEdge(Readers& readers, const PlayListItem& item, double edge,
                                      double gridRate, juce::int64 firstCandidate, juce::int64 lastCandidate)
{
    const auto centre = std::llround(edge * gridRate);

    std::vector<EdgeSource> sources;
    if (! addSources(sources, readers, item, static_cast<double>(centre) / gridRate, true))
        return {};

    const auto offset = bestOffset(sources, gridRate,
                                   static_cast<int>(std::max<juce::int64>(std::min(firstCandidate, centre) - centre, std::numeric_limits<int>::min())),
                                   static_cast<int>(std::min<juce::int64>(lastCandidate - centre, std::numeric_limits<int>::max())));
    if (! offset.has_value())
        return {};

    return static_cast<double>(centre + *offset) / gridRate;
}

/// What sounds around a timeline position: the clips of all tracks within
/// half a search window of it.
struct TimelineEdge {
    std::vector<PlayListItem*> items;

    /// The highest sample rate among the clips' files.
    double gridRate = 0.0;

    /// True when every clip can be searched: readable and at source speed.
    bool searchable = true;
};

TimelineEdge timelineEdgeAt(const AudioTrackContainer& container, double position)
{
    TimelineEdge edge;
    const juce::Range<double> window(position - ZeroCrossing::windowSeconds / 2.0,
                                     position + ZeroCrossing::windowSeconds / 2.0);

    for (const auto& track : container.getAudioTracks()) {
        for (const auto& item : track->getPlayListContainer()->getPlayListItems()) {
            if (! item->getAbsolutePositionRange(audium::seconds).intersects(window))
                continue;

            edge.items.push_back(item.get());

            if (isReadable(*item) && playsAtSourceSpeed(*item))
                edge.gridRate = std::max(edge.gridRate, item->getRegion()->getResourcesMaxSampleRate());
            else
                edge.searchable = false;
        }
    }

    return edge;
}

/// The timeline position, in clocks, of the best cut near @p position (in
/// seconds) through all the clips sounding there, or nothing when the
/// position is to stay.
///
/// A cut at the edge of a clip is that edge exactly. The candidates are
/// whole samples away from the position, not on the clip's own sample
/// grid, so the one that reads the clip's first sample, or the first one
/// after its last, lies up to half a sample beside the edge - and a split
/// that close inside the clip would leave a piece of no length to speak of.
std::optional<double> snappedTimelineClocks(Readers& readers, const AudioTrackContainer& container, double position)
{
    const auto edge = timelineEdgeAt(container, position);
    if (edge.items.empty() || ! edge.searchable)
        return {};

    std::vector<EdgeSource> sources;
    for (const auto* item : edge.items) {
        // where in its files the clip is at the position
        const auto edgeSeconds = item->getRegionData(audium::seconds).getStart()
                               + position - item->getAbsolutePosition(audium::seconds);
        if (! addSources(sources, readers, *item, edgeSeconds, false))
            return {};
    }

    // not before the start of the timeline
    const auto minOffset = -static_cast<int>(std::min<double>(std::floor(position * edge.gridRate), halfWindowAt(edge.gridRate)));
    const auto offset = bestOffset(sources, edge.gridRate, minOffset, std::numeric_limits<int>::max());
    if (! offset.has_value())
        return {};

    const auto cut = position + *offset / edge.gridRate;

    for (const auto* item : edge.items) {
        const auto halfSample = 0.5 / item->getRegion()->getResourcesMaxSampleRate() + 1.0e-9;
        const auto seconds = item->getAbsolutePositionRange(audium::seconds);
        const auto clocks = item->getAbsolutePositionRange(audium::clocks);

        if (std::abs(cut - seconds.getStart()) <= halfSample)
            return clocks.getStart();
        if (std::abs(cut - seconds.getEnd()) <= halfSample)
            return clocks.getEnd();
    }

    return container.getTempoProvider()->secondsToClocks(cut);
}

/// The selected range, in clocks, with each end at the best cut near it, or
/// nothing when neither end is to move. A range no longer than the search
/// window stays as it is: its two searches could pass each other.
std::optional<juce::Range<double>> snappedSelectedRange(Readers& readers, AudioTrackContainer& container)
{
    const auto& adapter = container.getAudioRegionAdapter();
    const auto range = adapter.getSelectedRange(audium::seconds);
    if (range.getLength() <= ZeroCrossing::windowSeconds)
        return {};

    const auto newStart = snappedTimelineClocks(readers, container, range.getStart());
    const auto newEnd = snappedTimelineClocks(readers, container, range.getEnd());
    if (! newStart.has_value() && ! newEnd.has_value())
        return {};

    const auto clocks = adapter.getSelectedRange(audium::clocks);
    return juce::Range<double>(newStart.value_or(clocks.getStart()), newEnd.value_or(clocks.getEnd()));
}

} // namespace

bool canSnapToZeroCrossings(const PlayListItem& item)
{
    return isReadable(item)
        && playsAtSourceSpeed(item)
        && item.getRegionData(audium::seconds).getLength() > ZeroCrossing::windowSeconds;
}

int snapClipsToZeroCrossings(AudioTrackContainer& container,
                             const std::vector<std::shared_ptr<PlayListItem>>& items)
{
    JUCE_ASSERT_MESSAGE_THREAD

    std::vector<std::shared_ptr<PlayListItem>> eligible;
    for (const auto& item : items)
        if (item != nullptr && canSnapToZeroCrossings(*item)
            && std::find(eligible.begin(), eligible.end(), item) == eligible.end())
            eligible.push_back(item);

    if (eligible.empty())
        return 0;

    // the step has to see the clips before the first change, a region copy
    // included: that is how it comes to own the copy and takes it out of
    // the region list again on undo
    auto action = std::make_unique<UndoablePlayListItemAction>(container, eligible);

    auto numSnapped = 0;
    auto detached = false;

    Readers readers;

    for (const auto& item : eligible) {
        const auto region = item->getRegion();
        const auto gridRate = region->getResourcesMaxSampleRate();
        const auto lastCandidate = std::llround(region->getResourceGroup()->getMaxLength(audium::seconds) * gridRate);

        // a clip is longer than the window (canSnapToZeroCrossings), so the
        // two searches cannot pass each other
        const auto window = item->getRegionData(audium::seconds);
        const auto position = item->getAbsolutePosition(audium::seconds);

        // the start moves outwards only as far as the timeline goes: the
        // clip moves with it, and it cannot start before zero
        const auto firstStart = std::max<juce::int64>(0, static_cast<juce::int64>(std::ceil((window.getStart() - position) * gridRate - 1.0e-6)));

        const auto newStart = snappedClipEdge(readers, *item, window.getStart(), gridRate, firstStart, lastCandidate);
        const auto newEnd = snappedClipEdge(readers, *item, window.getEnd(), gridRate, 0, lastCandidate);

        if (! newStart.has_value() && ! newEnd.has_value())
            continue;

        detached |= item->getPlayListContainer().detachSharedRegion(*item);

        // the audio stays put on the timeline: the clip starts later by
        // what its source window starts later
        const juce::Range<double> snapped(newStart.value_or(window.getStart()), newEnd.value_or(window.getEnd()));

        item->setRegionData(snapped, audium::seconds);
        item->setAbsolutePosition(position + snapped.getStart() - window.getStart(), audium::seconds);
        item->validateData();
        ++numSnapped;
    }

    action->storeNewState();
    if (numSnapped == 0 || action->isNoOp())
        return 0;

    // the copies show up in the Regions list
    if (detached)
        container.sendActionMessage(updateRightPanelAction);

    // performing the step publishes the clips as they are now
    const auto undoManager = container.getUndoManager();
    undoManager->perform(action.release(), "Snap to Zero Crossings");
    undoManager->beginNewTransaction();

    return numSnapped;
}

bool canSnapSelectedRangeToZeroCrossings(AudioTrackContainer& container)
{
    const auto range = container.getAudioRegionAdapter().getSelectedRange(audium::seconds);
    if (range.getLength() <= ZeroCrossing::windowSeconds)
        return false;

    const auto start = timelineEdgeAt(container, range.getStart());
    const auto end = timelineEdgeAt(container, range.getEnd());

    return start.searchable && end.searchable && ! (start.items.empty() && end.items.empty());
}

bool snapSelectedRangeToZeroCrossings(AudioTrackContainer& container)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (! canSnapSelectedRangeToZeroCrossings(container))
        return false;

    Readers readers;
    const auto snapped = snappedSelectedRange(readers, container);
    if (! snapped.has_value())
        return false;

    container.getAudioRegionAdapter().setSelectedRange(*snapped, audium::clocks);
    return true;
}

bool canSplitAtZeroCrossings(AudioTrackContainer& container, double position)
{
    const auto& adapter = container.getAudioRegionAdapter();

    if (adapter.anyRangeSelected()) {
        const auto range = adapter.getSelectedRange(audium::seconds);
        return adapter.canCreateRegion()
            && timelineEdgeAt(container, range.getStart()).searchable
            && timelineEdgeAt(container, range.getEnd()).searchable;
    }

    return adapter.canSplitAnyRegionAtPosition(position, audium::seconds)
        && timelineEdgeAt(container, position).searchable;
}

std::optional<double> splitAtZeroCrossings(AudioTrackContainer& container, double position)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (! canSplitAtZeroCrossings(container, position))
        return {};

    Readers readers;
    auto& adapter = container.getAudioRegionAdapter();
    const auto tempo = container.getTempoProvider();

    if (adapter.anyRangeSelected()) {
        if (const auto snapped = snappedSelectedRange(readers, container))
            adapter.setSelectedRange(*snapped, audium::clocks);

        adapter.splitRegions(tempo->secondsToClocks(position), audium::clocks);
        return adapter.getSelectedRange(audium::seconds).getStart();
    }

    // silence outside a clip rates as a clean cut, so a position close to a
    // clip's edge finds that edge - where there is nothing to split
    const auto cut = snappedTimelineClocks(readers, container, position).value_or(tempo->secondsToClocks(position));
    if (! adapter.canSplitAnyRegionAtPosition(cut, audium::clocks))
        return {};

    adapter.splitRegions(cut, audium::clocks);
    return tempo->clocksToSeconds(cut);
}

} // namespace audium
