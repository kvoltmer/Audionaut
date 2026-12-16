//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace audium
{

/**
 * A slider's edit as one undo step, however the value was changed.
 *
 * A mouse drag, a turn of the wheel, a typed value and a screen reader's
 * "set value" reach a slider between its drag-start and drag-end callbacks,
 * and the owner brackets its undo step with those. An arrow key does not:
 * the value changes with no drag around it. This takes the slider's three
 * callbacks and opens the same bracket for such a change itself: begin()
 * before the first one, end() once the keys have rested for pauseMs, so a
 * held or repeated key is one step, as a drag is.
 *
 * An edit left open is closed before anything that must not find it open:
 * the next edit on any slider (the track's bracket holds one edit at a
 * time), undo and redo (finishAll(), called by the commands), and the
 * owner's end (the destructor). Keep it the owner's last member, so the
 * closing step still finds the rest of the owner.
 *
 * Message thread only.
 */
class UndoableSliderEdit final : private juce::Timer
{
public:
    static constexpr int pauseMs = 700;

    struct Edit
    {
        std::function<void()> begin;    ///< remembers what the step goes back to
        std::function<void()> change;   ///< takes the slider's value, live
        std::function<void()> end;      ///< records the step, where something changed
    };

    UndoableSliderEdit() = default;
    ~UndoableSliderEdit() override { finish(); }

    /// Takes over the slider's onDragStart, onValueChange and onDragEnd.
    void attach (juce::Slider& slider, Edit newEdit)
    {
        finish();
        edit = std::move (newEdit);

        slider.onDragStart = [this]
        {
            finishAll();
            dragging = true;
            juce::NullCheckedInvocation::invoke (edit.begin);
        };
        slider.onValueChange = [this]
        {
            if (! dragging && ! open) {
                finishAll();
                open = true;
                openEdits().push_back (this);
                juce::NullCheckedInvocation::invoke (edit.begin);
            }
            juce::NullCheckedInvocation::invoke (edit.change);
            if (open)
                startTimer (pauseMs);
        };
        slider.onDragEnd = [this]
        {
            if (std::exchange (dragging, false))
                juce::NullCheckedInvocation::invoke (edit.end);
        };
    }

    /// A change the owner makes itself (a typed level, say), as one step at once.
    template <typename Change>
    void asOneStep (Change&& makeChange)
    {
        finishAll();
        dragging = true;
        juce::NullCheckedInvocation::invoke (edit.begin);
        makeChange();
        dragging = false;
        juce::NullCheckedInvocation::invoke (edit.end);
    }

    /// True between an arrow key's change and the step it becomes.
    bool isOpen() const noexcept { return open; }

    /// Closes this slider's open edit, if any: the step is recorded now.
    void finish()
    {
        stopTimer();
        if (! std::exchange (open, false))
            return;
        auto& edits = openEdits();
        edits.erase (std::remove (edits.begin(), edits.end(), this), edits.end());
        juce::NullCheckedInvocation::invoke (edit.end);
    }

    /// True while any slider's edit by key waits to become its step: there is something to undo that the undo manager does not hold yet.
    static bool anyOpen() { return ! openEdits().empty(); }

    /// Closes every open edit. Undo and redo call this first, so the step they take back is the last one made.
    static void finishAll()
    {
        const auto edits = openEdits();   // a copy: finish() takes each out of the list
        for (auto* each : edits)
            each->finish();
    }

private:
    void timerCallback() override { finish(); }

    static std::vector<UndoableSliderEdit*>& openEdits()
    {
        static std::vector<UndoableSliderEdit*> edits;
        return edits;
    }

    Edit edit;
    bool dragging = false;
    bool open = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (UndoableSliderEdit)
};

} // namespace audium
