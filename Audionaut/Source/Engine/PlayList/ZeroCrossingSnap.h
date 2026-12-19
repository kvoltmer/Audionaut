//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <memory>
#include <optional>
#include <vector>

namespace audium {

class AudioTrackContainer;
class PlayListItem;

/**
 * Moves clip edges to a nearby zero crossing of the clip's source audio, so
 * a hard cut does not start or end mid-waveform.
 *
 * The search looks at a short window centred on the edge and rates every
 * possible cut in it: a cut at sample k is good when the signal changes sign
 * between k - 1 and k, better when it does so upwards, better the smaller
 * sample k is and the closer the cut stays to the edge. With several source
 * channels the ratings add up, so the result is one cut for all of them -
 * the best compromise, not a crossing in every channel. An edge with no
 * acceptable cut in its window stays where it is.
 *
 * Both edges use the same rule (the start edge begins at sample k, the end
 * edge ends before it), so the two pieces of a split find the same cut and
 * stay contiguous.
 */
namespace ZeroCrossing {

/// The length of the search window; an edge moves by at most half of it.
constexpr double windowSeconds = 0.01;

/// Added to a cut's rating when the signal does not change sign at it.
constexpr float sameSignPenalty = 0.4f;

/// Added to a cut's rating when the signal crosses zero downwards.
constexpr float downwardPenalty = 0.1f;

/// Added to a cut's rating at the border of the window, growing linearly
/// from nothing at the edge's own position.
constexpr float distancePenalty = 0.1f;

/// The worst rating an edge still moves for, with one channel and per
/// channel with several.
constexpr float maxRatingOneChannel = 0.2f;
constexpr float maxRatingPerChannel = 0.6f;

/**
 * Picks the best cut among the candidates of a window.
 *
 * @param channels   One vector per source channel, all of the same size:
 *                   the sample before the first candidate, then one sample
 *                   per candidate. Candidate i cuts between element i and
 *                   element i + 1.
 * @param centre     The candidate at the edge's present position.
 * @param halfWindow The distance, in candidates, at which the distance
 *                   penalty is reached in full.
 * @return The index of the best candidate, or nothing when there is no
 *         candidate or the best one is not good enough.
 */
std::optional<int> findBestCut(const std::vector<std::vector<float>>& channels, int centre, int halfWindow);

} // namespace ZeroCrossing

/**
 * True when the clip's edges can be snapped: its source can be read (not
 * recording, no missing file), it is longer than the search window and it
 * plays at its original speed. A stretched or tempo-locked clip is not
 * eligible - what it plays at an edge is the stretcher's output, not the
 * source sample the search would look at.
 */
bool canSnapToZeroCrossings(const PlayListItem& item);

/**
 * Snaps the start and the end of the eligible clips among @p items to a
 * zero crossing (see ZeroCrossing), as one undo step. The audio stays where
 * it is on the timeline; a clip sharing its region with others gets a copy
 * of its own first, as an edge drag gives it. Message thread only.
 *
 * @return The number of clips with an edge that moved.
 */
int snapClipsToZeroCrossings(AudioTrackContainer& container,
                             const std::vector<std::shared_ptr<PlayListItem>>& items);

/**
 * True when the selected range can be snapped: it is longer than the search
 * window, a clip sounds at one of its two ends at least, and none of the
 * clips at its ends is stretched, tempo-locked, recording or missing its
 * file.
 */
bool canSnapSelectedRangeToZeroCrossings(AudioTrackContainer& container);

/**
 * Moves the start and the end of the selected range to a zero crossing
 * (see ZeroCrossing) of what sounds there: the clips of all tracks at that
 * position, each silent outside its own extent. An end with no clip at it
 * stays. Changes the selection only, no clip. Message thread only.
 *
 * @return True when an end of the range moved.
 */
bool snapSelectedRangeToZeroCrossings(AudioTrackContainer& container);

/**
 * True when Split can cut at zero crossings: Split itself is possible - a
 * clip lies under the selected range, or under @p position when no range is
 * selected - and none of the clips at the cuts is stretched, tempo-locked,
 * recording or missing its file.
 *
 * @param position The play position, in seconds; where Split cuts when no
 *                 range is selected.
 */
bool canSplitAtZeroCrossings(AudioTrackContainer& container, double position);

/**
 * Splits as Split does, with every cut moved to a zero crossing (see
 * ZeroCrossing) of what sounds there first: the two ends of the selected
 * range, which moves along, or @p position when no range is selected. A cut
 * with no acceptable crossing near it is made where it was asked for. One
 * undo step, the one Split makes. Message thread only.
 *
 * @param position The play position, in seconds.
 * @return The timeline position, in seconds, of the first cut, or nothing
 *         when nothing was split - also when the crossing found is the edge
 *         of the clip.
 */
std::optional<double> splitAtZeroCrossings(AudioTrackContainer& container, double position);

} // namespace audium
