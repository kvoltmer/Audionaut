//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>

namespace audium
{

/**
    The level a meter reads: the peak of the blocks rendered in the last
    moment, not of the last block alone.

    A meter asks for the level at its own pace, and no faster than blocks are
    rendered. The peak of the last block alone never reaches it for most of
    the blocks: a click that fits into one block showed on the meter for some
    of its hits and not for others. Here a peak stays until a higher one
    comes or the hold time has passed, long enough for every meter to read it
    at least once; the fall of the bar is the meter's own business.

    push() on the thread that renders (one thread per level and block), get()
    on any thread.
*/
class MeterLevel
{
public:
    /// How long a peak is kept: a few readings of a meter, too short to see as a hold.
    static constexpr double holdSeconds = 0.05;

    /// Before rendering starts, and when the sample rate changes.
    void prepare (double sampleRate) noexcept
    {
        holdSamples = sampleRate > 0.0 ? static_cast<int> (std::lround (holdSeconds * sampleRate)) : 0;
        held = 0.0f;
        age = 0;
        level.store (0.0f, std::memory_order_relaxed);
    }

    /// The block's extremes, as a level: the larger of the two magnitudes.
    template <typename Sample>
    static float peakOf (Sample minimum, Sample maximum) noexcept
    {
        return static_cast<float> (std::max (std::abs (minimum), std::abs (maximum)));
    }

    /// A rendered block's peak, and how many samples the block had.
    void push (float blockPeak, int numSamples) noexcept
    {
        if (blockPeak >= held || age >= holdSamples) {
            held = blockPeak;
            age = 0;
        }

        age += std::max (0, numSamples);
        level.store (held, std::memory_order_relaxed);
    }

    float get() const noexcept { return level.load (std::memory_order_relaxed); }

private:
    std::atomic<float> level { 0.0f };
    float held = 0.0f;      // the peak being kept; render thread
    int age = 0;            // samples rendered since its block began; render thread
    int holdSamples = 0;
};

} // namespace audium
