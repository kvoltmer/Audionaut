//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <algorithm>
#include <vector>

#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"

namespace audium
{

/**
 * @brief A row of the play list table: a clip, or the gap in front of one.
 *
 * The table shows a track's clips in timeline order and, between them, a
 * row for every stretch of the timeline no clip covers. So a row number is
 * not a play list index; the rows built by buildPlayListRows() map one to
 * the other.
 */
struct PlayListRow
{
    /// The clip's index in the play list; for a gap, that of the clip behind it.
    int itemIndex = -1;
    bool isGap = false;
    /// Length of the gap in seconds (0 for a clip).
    double gapSeconds = 0.0;

    bool operator== (const PlayListRow&) const = default;
};

/// Gaps shorter than this get no row: positions are sums, and two clips
/// placed back to back may miss each other by a rounding error.
inline constexpr double playListGapThresholdSeconds = 0.001;

/**
 * @brief The rows of a play list: its clips in order, a gap row in front of
 *        every clip that starts after everything before it has ended.
 *
 * Time before the first clip counts as a gap. Clips that overlap, and a
 * clip lying inside a longer one, leave none.
 */
inline std::vector<PlayListRow> buildPlayListRows (const PlayListContainer& playList)
{
    // what a gap is, is the play list's to say (getGapsBefore); here it
    // only has to be long enough to be worth a row
    const auto gaps = playList.getGapsBefore (audium::seconds);

    std::vector<PlayListRow> rows;
    rows.reserve (gaps.size() * 2);

    for (auto index = 0; index < static_cast<int> (gaps.size()); ++index)
    {
        const auto gap = gaps[static_cast<size_t> (index)];
        if (gap > playListGapThresholdSeconds)
            rows.push_back ({ index, true, gap });

        rows.push_back ({ index, false, 0.0 });
    }

    return rows;
}

/// The row showing the clip with this play list index, or -1.
inline int rowForItem (const std::vector<PlayListRow>& rows, int itemIndex)
{
    for (size_t i = 0; i < rows.size(); ++i)
        if (! rows[i].isGap && rows[i].itemIndex == itemIndex)
            return static_cast<int> (i);
    return -1;
}

/// The play list index of the clip a row shows, or -1 for a gap row and
/// for a row there is none of.
inline int itemForRow (const std::vector<PlayListRow>& rows, int row)
{
    if (row < 0 || row >= static_cast<int> (rows.size()) || rows[static_cast<size_t> (row)].isGap)
        return -1;
    return rows[static_cast<size_t> (row)].itemIndex;
}

} // namespace audium
