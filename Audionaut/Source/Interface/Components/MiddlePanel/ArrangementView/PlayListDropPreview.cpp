//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "PlayListDropPreview.h"

#include <algorithm>
#include <cmath>

#include "Engine/PlayList/PlayListContainer.h"
#include "Interface/Components/MiddlePanel/ArrangementView/AudioTrackComponent.h"

namespace
{
    constexpr double glideMs = 200.0;
    constexpr int framesPerSecond = 60;
}

PlayListDropPreview::PlayListDropPreview (std::shared_ptr<ZoomHandler> zoomHandler_, LaneFinder laneFinder_)
    : zoomHandler (std::move (zoomHandler_)),
      laneFinder (std::move (laneFinder_))
{
}

PlayListDropPreview::~PlayListDropPreview()
{
    stopTimer();
}

void PlayListDropPreview::showMove (std::shared_ptr<audium::AudioTrack> track,
                                    int sourceIndex, audium::PlayListPlace place, int itemIndex)
{
    if (track == nullptr)
        return;

    show (track, track->getPlayListContainer()->previewMove (sourceIndex, place, itemIndex));
}

void PlayListDropPreview::showInsert (std::shared_ptr<audium::AudioTrack> track,
                                      const std::vector<double>& lengths, audium::PlayListPlace place, int itemIndex)
{
    if (track == nullptr)
        return;

    show (track, track->getPlayListContainer()->previewInsert (lengths, place, itemIndex));
}

void PlayListDropPreview::show (std::shared_ptr<audium::AudioTrack> track, const std::vector<double>& starts)
{
    const auto& items = track->getPlayListContainer()->getPlayListItems();
    if (starts.size() != items.size())
    {
        clear();
        return;
    }

    Targets targets;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto offset = starts[i] - items[i]->getAbsolutePosition (audium::clocks);
        if (std::abs (offset) > 1.0e-6)
            targets.emplace_back (items[i].get(), offset);
    }

    glideTo (track, targets);
}

void PlayListDropPreview::clear()
{
    if (auto track = shownTrack.lock())
        glideTo (track, {});
    else
        reset();
}

void PlayListDropPreview::glideTo (std::shared_ptr<audium::AudioTrack> track, const Targets& targets)
{
    if (shownTrack.lock() != track)
    {
        reset();
        shownTrack = track;
    }

    // a drag asks for the same again with every move of the mouse
    if (targets == shownTargets)
        return;
    shownTargets = targets;

    // every clip glides on from where it is shown now: those the preview
    // has moved already, to their new place or back, and those it moves now
    std::vector<Clip> next;
    for (const auto& item : track->getPlayListContainer()->getPlayListItems())
    {
        const auto known = std::find_if (clips.begin(), clips.end(),
                                         [&] (const Clip& clip) { return clip.item.lock() == item; });
        const auto wanted = std::find_if (targets.begin(), targets.end(),
                                          [&] (const auto& target) { return target.first == item.get(); });

        const auto shown = known != clips.end() ? known->shown : 0.0;
        const auto target = wanted != targets.end() ? wanted->second : 0.0;
        if (shown != 0.0 || target != 0.0)
            next.push_back ({ item, shown, target, shown });
    }
    clips = std::move (next);

    if (clips.empty())
    {
        reset();
        return;
    }

    glideStartMs = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (framesPerSecond);
}

void PlayListDropPreview::finish()
{
    stopTimer();

    for (auto& clip : clips)
        clip.shown = clip.target;

    // the lane keeps the offsets until it lays its clips out for the play
    // list as it is after the drop; dropping them now would show the clips
    // at their old places for a moment
    pushToLane (true);

    clips.clear();
    shownTargets.clear();
    shownTrack.reset();
}

void PlayListDropPreview::reset()
{
    stopTimer();
    clips.clear();
    shownTargets.clear();
    pushToLane();
    shownTrack.reset();
}

void PlayListDropPreview::timerCallback()
{
    const auto elapsed = juce::Time::getMillisecondCounterHiRes() - glideStartMs;
    const auto progress = juce::jlimit (0.0, 1.0, elapsed / glideMs);
    const auto eased = 1.0 - std::pow (1.0 - progress, 3.0);   // cubic ease-out

    for (auto& clip : clips)
        clip.shown = clip.from + (clip.target - clip.from) * eased;

    if (progress >= 1.0)
    {
        stopTimer();
        std::erase_if (clips, [] (const Clip& clip) { return clip.target == 0.0; });
    }

    pushToLane();

    if (clips.empty())
        shownTrack.reset();
}

void PlayListDropPreview::pushToLane (bool endAtNextLayout)
{
    auto track = shownTrack.lock();
    if (track == nullptr)
        return;

    auto* lane = dynamic_cast<AudioTrackComponent*> (laneFinder (*track));
    if (lane == nullptr)
        return;

    auto playList = track->getPlayListContainer();
    std::vector<float> offsets;
    for (const auto& clip : clips)
    {
        const auto index = playList->getPlayListItemIndex (clip.item.lock().get());
        if (index < 0)
            continue;   // deleted meanwhile

        if (offsets.empty())
            offsets.resize (playList->getPlayListItems().size(), 0.0f);

        // whole pixels: the clip's picture is not drawn anew to be moved
        offsets[static_cast<size_t> (index)] = static_cast<float> (std::round (zoomHandler->clocksToX (clip.shown)));
    }

    lane->setItemOffsets (std::move (offsets), endAtNextLayout);
}
