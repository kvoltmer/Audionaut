//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace audium
{

/**
 * @brief Where an item goes in a play list, relative to another item.
 *
 * The play list reads as a row of clips and the gaps between them, and a
 * gap is an element of that row like a clip:
 *
 * - beforeItem: directly in front of the item, ending where it starts. A
 *   gap in front of the item shrinks by the new item's length and nothing
 *   moves.
 * - afterItem: directly behind the item. A gap behind the item shrinks by
 *   the new item's length and nothing moves.
 * - intoGapBeforeItem: in place of the gap in front of the item. It starts
 *   where the gap starts, and the item and everything behind it follow it
 *   directly: they move left by what is left of the gap.
 *
 * In all three, a gap shorter than the new item (or none at all) is used
 * up, and everything behind moves right by what it lacks. Whatever moves,
 * moves by the same amount, so the other gaps keep their width.
 */
enum class PlayListPlace
{
    beforeItem,
    afterItem,
    intoGapBeforeItem
};

/**
 * @brief The time an item of a play list covers, and nothing else of it.
 *
 * The rules by which a play list makes room for an item (see PlayListPlace)
 * are arithmetic on these, apart from the items: PlayListContainer applies
 * what the functions below work out, and a preview of a drop asks them
 * without changing anything.
 */
struct PlayListSlot
{
    double start = 0.0;
    double length = 0.0;

    double end() const { return start + length; }
};

/// How far the slots in front of the one with this index reach: the end of
/// the last of them, or of a longer one before that which covers it.
inline double furthestEndBefore (const std::vector<PlayListSlot>& slots, int index)
{
    const auto count = std::min (std::max (index, 0), static_cast<int> (slots.size()));

    auto furthestEnd = 0.0;
    for (auto i = 0; i < count; ++i)
        furthestEnd = std::max (furthestEnd, slots[static_cast<size_t> (i)].end());
    return furthestEnd;
}

/** Where a new slot goes, and what has to move for it. */
struct PlayListPlacement
{
    int insertIndex = 0;     ///< the new slot's index among those there are
    double position = 0.0;   ///< its start
    double shift = 0.0;      ///< what the slots from insertIndex on move by
};

/** Works out the place of a slot of this length; see PlayListPlace. */
inline PlayListPlacement planPlace (const std::vector<PlayListSlot>& slots,
                                    double length,
                                    PlayListPlace place,
                                    int itemIndex)
{
    const auto numItems = static_cast<int> (slots.size());
    auto start = [&] (int index) { return slots[static_cast<size_t> (index)].start; };

    // an empty list, and a place relative to an item there is none of
    // behind the last one, take the item at the end
    if (numItems == 0 || itemIndex >= numItems)
    {
        place = PlayListPlace::afterItem;
        itemIndex = numItems - 1;
    }
    itemIndex = std::max (itemIndex, place == PlayListPlace::afterItem ? -1 : 0);

    // positions are sums: a fit must not hang on the last bit
    auto lacking = [length] (double gap) { return length - gap > 1.0e-6 ? length - gap : 0.0; };

    PlayListPlacement result;
    result.insertIndex = itemIndex;

    switch (place)
    {
        case PlayListPlace::beforeItem:
        {
            // it ends where the item starts, as far as the gap in front
            // of that has room for it
            const auto gapStart = furthestEndBefore (slots, itemIndex);
            const auto gap = std::max (0.0, start (itemIndex) - gapStart);
            result.shift = lacking (gap);
            result.position = result.shift > 0.0 ? std::min (gapStart, start (itemIndex))
                                                 : start (itemIndex) - length;
            break;
        }

        case PlayListPlace::afterItem:
            result.insertIndex = itemIndex + 1;
            if (itemIndex >= 0)
            {
                // behind the item, and behind any longer one in front of
                // it that still covers that time
                result.position = furthestEndBefore (slots, result.insertIndex);
                if (result.insertIndex < numItems)
                {
                    // an item behind that overlaps this one (a crossfade): the
                    // new one starts with it, or it would sort behind it
                    result.position = std::min (result.position, start (result.insertIndex));
                    result.shift = lacking (start (result.insertIndex) - result.position);
                }
            }
            break;

        case PlayListPlace::intoGapBeforeItem:
        {
            // the new item takes the gap's place: what is behind follows
            // it directly, left or right as the lengths differ
            const auto gapStart = furthestEndBefore (slots, itemIndex);
            const auto gap = std::max (0.0, start (itemIndex) - gapStart);
            result.position = std::min (gapStart, start (itemIndex));
            result.shift = length - gap;
            break;
        }
    }

    return result;
}

/** What a move of one slot to another place does to all of them. */
struct PlayListMove
{
    /// False when the place is where the slot is; nothing below is set then.
    bool moves = false;
    /// The start of every slot afterwards, by its index before the move.
    std::vector<double> starts;
    /// Where the moved slot goes among the others, before they are sorted
    /// by start: it stays in front of one that starts where it does.
    int insertIndex = 0;
};

/**
 * Works out a move of the slot at currentIndex; see PlayListPlace. The slot
 * leaves no gap where it was: the others move left by the time it alone
 * covered in front of them. Moved onto a gap next to itself it stays in its row, and
 * that gap closes.
 */
inline PlayListMove planMove (const std::vector<PlayListSlot>& slots,
                              int currentIndex,
                              PlayListPlace place,
                              int itemIndex)
{
    PlayListMove result;
    const auto numItems = static_cast<int> (slots.size());
    if (currentIndex < 0 || currentIndex >= numItems)
        return result;

    // in front of or behind itself is where it is
    if (itemIndex == currentIndex && place != PlayListPlace::intoGapBeforeItem)
        return result;

    const auto moved = slots[static_cast<size_t> (currentIndex)];

    // and so is directly behind the item it follows, or directly in front
    // of the one that follows it
    const auto touches = [] (double a, double b) { return std::abs (a - b) <= 1.0e-6; };
    if (place == PlayListPlace::afterItem && itemIndex == currentIndex - 1 && itemIndex >= 0
        && touches (slots[static_cast<size_t> (itemIndex)].end(), moved.start))
        return result;
    if (place == PlayListPlace::beforeItem && itemIndex == currentIndex + 1 && itemIndex < numItems
        && touches (slots[static_cast<size_t> (itemIndex)].start, moved.end()))
        return result;

    // Onto the gap in front of itself or the one behind itself, the slot
    // takes that gap's place next to where it is: the gap closes, and the
    // one on its other side keeps its width. Taken out first, the slot
    // would leave the two as one gap, and that would go as a whole.
    if (place == PlayListPlace::intoGapBeforeItem
        && (itemIndex == currentIndex || itemIndex == currentIndex + 1)
        && itemIndex < numItems)
    {
        const auto gap = slots[static_cast<size_t> (itemIndex)].start - furthestEndBefore (slots, itemIndex);
        if (gap <= 0.0)
            return result;

        result.moves = true;
        result.insertIndex = currentIndex;
        result.starts.reserve (slots.size());
        for (auto i = 0; i < numItems; ++i)
            result.starts.push_back (slots[static_cast<size_t> (i)].start - (i >= itemIndex ? gap : 0.0));
        return result;
    }

    // The slot leaves the list, and no gap: the time it alone covered goes,
    // and each of the others moves left by what of that lay in front of it.
    // Behind the slot that is its length, less where the next one overlapped
    // it and where one in front reaches past its start (a crossfade, or a
    // longer clip it lies in). A clip inside it comes up by less than the
    // clips behind it: only by the part in front of that clip.
    auto others = slots;
    others.erase (others.begin() + currentIndex);

    auto coveredUntil = moved.start;   // by the others, as far as it matters
    auto removed = 0.0;
    for (auto& other : others)
    {
        const auto end = other.end();
        removed += std::max (0.0, std::min (other.start, moved.end()) - coveredUntil);
        other.start -= removed;
        coveredUntil = std::max (coveredUntil, end);
    }

    // the indices behind it moved up by one; its own, for the gap in front
    // of it, is now that of the slot that followed it
    if (itemIndex > currentIndex)
        --itemIndex;

    const auto placement = planPlace (others, moved.length, place, itemIndex);

    result.moves = true;
    result.insertIndex = placement.insertIndex;
    result.starts.resize (slots.size());
    for (auto i = 0; i < numItems; ++i)
    {
        if (i == currentIndex)
        {
            result.starts[static_cast<size_t> (i)] = placement.position;
            continue;
        }

        const auto other = i < currentIndex ? i : i - 1;
        result.starts[static_cast<size_t> (i)] = others[static_cast<size_t> (other)].start
                                               + (other >= placement.insertIndex ? placement.shift : 0.0);
    }
    return result;
}

/** What putting new slots into a play list does to it. */
struct PlayListInsert
{
    /// The start of every slot there was, by its index before.
    std::vector<double> starts;
    /// The start of every new slot, in the order they were given.
    std::vector<double> newStarts;
    /// The list afterwards, in its order: the index of a slot there was,
    /// or -1 - k for the k-th new one.
    std::vector<int> order;
};

/**
 * Works out what happens when new slots of these lengths are put in: the
 * first at the place given, each further one following the one before it -
 * into what is left of the gap, or else directly behind it. This is the one
 * place that says so: a drop applies the result, a preview shows it.
 */
inline PlayListInsert planInsert (const std::vector<PlayListSlot>& slots,
                                  const std::vector<double>& lengths,
                                  PlayListPlace place,
                                  int itemIndex)
{
    struct Entry { PlayListSlot slot; int origin; };   // origin as in PlayListInsert::order
    std::vector<Entry> entries;
    entries.reserve (slots.size() + lengths.size());
    for (size_t i = 0; i < slots.size(); ++i)
        entries.push_back ({ slots[i], static_cast<int> (i) });

    std::vector<PlayListSlot> current = slots;
    for (size_t k = 0; k < lengths.size(); ++k)
    {
        const auto length = lengths[k];
        const auto origin = -1 - static_cast<int> (k);

        const auto placement = planPlace (current, length, place, itemIndex);
        for (auto i = static_cast<size_t> (placement.insertIndex); i < entries.size(); ++i)
            entries[i].slot.start += placement.shift;

        entries.insert (entries.begin() + placement.insertIndex, { { placement.position, length }, origin });

        // stable, so it stays in front of one that starts where it does
        std::stable_sort (entries.begin(), entries.end(),
                          [] (const Entry& a, const Entry& b) { return a.slot.start < b.slot.start; });

        auto index = 0;
        current.clear();
        for (size_t i = 0; i < entries.size(); ++i)
        {
            if (entries[i].origin == origin)
                index = static_cast<int> (i);
            current.push_back (entries[i].slot);
        }

        if (place == PlayListPlace::intoGapBeforeItem)
        {
            itemIndex = index + 1;
        }
        else
        {
            place = PlayListPlace::afterItem;
            itemIndex = index;
        }
    }

    PlayListInsert result;
    result.starts.assign (slots.size(), 0.0);
    result.newStarts.assign (lengths.size(), 0.0);
    result.order.reserve (entries.size());
    for (const auto& entry : entries)
    {
        result.order.push_back (entry.origin);
        if (entry.origin >= 0)
            result.starts[static_cast<size_t> (entry.origin)] = entry.slot.start;
        else
            result.newStarts[static_cast<size_t> (-1 - entry.origin)] = entry.slot.start;
    }
    return result;
}

} // namespace audium
