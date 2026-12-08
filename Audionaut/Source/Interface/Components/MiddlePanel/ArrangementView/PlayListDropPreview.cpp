//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "PlayListDropPreview.h"

#include <algorithm>
#include <cmath>

#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Resource/audium_AudioThumbnail.h"
#include "Interface/Components/MiddlePanel/ArrangementView/AudioTrackComponent.h"

namespace
{
    constexpr double glideMs = 200.0;
    constexpr int framesPerSecond = 60;
}

std::vector<PlayListDropGhost> PlayListDropGhost::ofRegions (const std::vector<std::shared_ptr<audium::AudioRegion>>& regions,
                                                             double startClocks)
{
    std::vector<PlayListDropGhost> ghosts;
    auto start = startClocks;
    for (const auto& region : regions)
    {
        const auto length = region->getRegionData (audium::clocks).getLength();
        ghosts.push_back ({ region, start, length });
        start += length;
    }
    return ghosts;
}

PlayListDropGhost PlayListDropGhost::ofItem (const audium::PlayListItem& item, double startClocks)
{
    // the timeline extent: a re-pitched clip is longer or shorter than its region
    return { item.getRegion(), startClocks, item.getDurationTime (audium::clocks) };
}

double PlayListDropGhost::endOf (const std::vector<PlayListDropGhost>& ghosts, double fallback)
{
    auto end = fallback;
    for (const auto& ghost : ghosts)
        end = std::max (end, ghost.startClocks + ghost.lengthClocks);
    return end;
}

double PlayListDropGhost::clocksOfSeconds (const ZoomHandler& zoomHandler, double startClocks, double seconds)
{
    const auto endX = zoomHandler.clocksToX (startClocks) + zoomHandler.secondsToX (seconds) - zoomHandler.secondsToX (0.0);
    return zoomHandler.xToClocks (endX) - startClocks;
}

const PlayListDropGhost& DraggedAudioFiles::asClip (const juce::StringArray& files_,
                                                    audium::AudioResourceContainer& resources)
{
    constexpr int pollMs = 50;        // see timerCallback()
    constexpr int filesPerCall = 2;   // opening a file takes its time; the drag asks again as it moves

    if (files_ != files)
    {
        auto again = std::move (showAgain);   // the one hovering asks for other files
        const auto shown = shownOnTracksEach;
        forget();
        showAgain = std::move (again);
        shownOnTracksEach = shown;
        files = files_;
    }
    lastAskedMs = juce::Time::getMillisecondCounter();
    if (! isTimerRunning())
        startTimer (pollMs);

    for (auto read = 0; read < filesPerCall && numRead < files.size(); ++read, ++numRead)
    {
        const juce::File file (files[numRead]);
        auto thumbnail = resources.getThumbnailForFile (file);
        if (thumbnail == nullptr)
            continue;   // no audio, or not to be read before it is dropped

        if (numAudio++ == 0)
        {
            clip.fileSeconds = thumbnail->getTotalLength();
            clip.name = file.getFileNameWithoutExtension();
        }

        PlayListDropGhost fileClip;
        fileClip.fileSeconds = thumbnail->getTotalLength();
        fileClip.name = file.getFileNameWithoutExtension();

        for (auto channel = 0; channel < thumbnail->getNumChannels(); ++channel)
        {
            clip.fileChannels.push_back ({ file, channel });
            fileClip.fileChannels.push_back ({ file, channel });
        }
        fileClips.push_back (std::move (fileClip));

        thumbnails.push_back (thumbnail);
    }

    return clip;
}

PlayListDropGhost DraggedAudioFiles::asClipAt (const juce::StringArray& files_, audium::AudioResourceContainer& resources,
                                              const ZoomHandler& zoomHandler, double startClocks)
{
    auto placed = asClip (files_, resources);
    placed.startClocks = startClocks;
    placed.lengthClocks = PlayListDropGhost::clocksOfSeconds (zoomHandler, startClocks, placed.fileSeconds);
    return placed;
}

std::vector<PlayListDropGhost> DraggedAudioFiles::asClipsInSequenceAt (const ZoomHandler& zoomHandler, double startClocks) const
{
    auto placed = fileClips;
    for (auto& fileClip : placed)
    {
        fileClip.startClocks = startClocks;
        fileClip.lengthClocks = PlayListDropGhost::clocksOfSeconds (zoomHandler, startClocks, fileClip.fileSeconds);
        startClocks += fileClip.lengthClocks;
    }
    return placed;
}

std::vector<PlayListDropGhost> DraggedAudioFiles::asClipsOnTracksAt (const ZoomHandler& zoomHandler, double startClocks) const
{
    auto placed = fileClips;
    for (auto& fileClip : placed)
    {
        fileClip.startClocks = startClocks;
        fileClip.lengthClocks = PlayListDropGhost::clocksOfSeconds (zoomHandler, startClocks, fileClip.fileSeconds);
    }
    return placed;
}

bool DraggedAudioFiles::onTracksEach()
{
    return juce::ModifierKeys::getCurrentModifiersRealtime().isCommandDown();
}

audium::AudioTrackContainer::ImportPlacement DraggedAudioFiles::placementAsShown (juce::Component& inside, bool onClip)
{
    using Placement = audium::AudioTrackContainer::ImportPlacement;

    std::optional<bool> shown;
    if (auto* dragged = of (inside))
        shown = dragged->shownOnTracksEach;

    if (shown.has_value() ? *shown : onTracksEach())
        return Placement::separateTracks;
    return onClip ? Placement::stackedChannels : Placement::backToBack;
}

DraggedAudioFiles* DraggedAudioFiles::of (juce::Component& inside)
{
    if (auto* host = inside.findParentComponentOfClass<PlayListDropPreviewHost>())
        return &host->getPlayListDropPreview().getDraggedFiles();
    return nullptr;
}

void DraggedAudioFiles::whileHovering (bool shownOnTracksEach_, std::function<void()> showAgain_)
{
    showAgain = std::move (showAgain_);
    shownOnTracksEach = shownOnTracksEach_;
}

void DraggedAudioFiles::stopHovering()
{
    showAgain = nullptr;
    shownOnTracksEach.reset();
}

void DraggedAudioFiles::timerCallback()
{
    constexpr juce::uint32 keepMs = 60000;   // over the gaps between lanes and a rest of the mouse

    if (juce::Time::getMillisecondCounter() - lastAskedMs < keepMs)
    {
        // the key went down or up under a resting mouse
        if (showAgain != nullptr && shownOnTracksEach.has_value() && onTracksEach() != *shownOnTracksEach)
        {
            // taken as shown, should it not say so itself: it is not
            // asked with every tick
            shownOnTracksEach = onTracksEach();
            const auto again = showAgain;   // it sets itself anew
            again();
        }
        // files still to be read: the mouse may rest, and a drag inside
        // the app says nothing then
        else if (showAgain != nullptr && numRead < files.size())
        {
            const auto again = showAgain;
            again();
        }
        return;
    }

    // Nobody asked for a long while: the drag is gone, by a drop elsewhere
    // or none at all. All of it goes - the thumbnails, and what was read:
    // the files may be others under the same names by the next drag.
    // (Letting go of the thumbnails alone, sooner, had every lane open the
    // files again as it drew them.)
    forget();
}

void DraggedAudioFiles::forget()
{
    stopTimer();
    showAgain = nullptr;
    shownOnTracksEach.reset();
    files.clear();
    numRead = 0;
    numAudio = 0;
    clip = {};
    fileClips.clear();
    thumbnails.clear();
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

    show (track, track->getPlayListContainer()->previewMove (sourceIndex, place, itemIndex), {});
}

void PlayListDropPreview::showInsert (std::shared_ptr<audium::AudioTrack> track,
                                      const std::vector<std::shared_ptr<audium::AudioRegion>>& regions,
                                      audium::PlayListPlace place, int itemIndex)
{
    if (track == nullptr)
        return;

    std::vector<double> lengths;
    for (const auto& region : regions)
        lengths.push_back (region->getRegionData (audium::clocks).getLength());

    // where the clips there are go, and where each new one does
    const auto plan = track->getPlayListContainer()->previewInsert (lengths, place, itemIndex);

    Ghosts newClips;
    for (size_t k = 0; k < regions.size() && k < plan.newStarts.size(); ++k)
        newClips.push_back ({ regions[k], plan.newStarts[k], lengths[k] });

    show (track, plan.starts, newClips);
}

void PlayListDropPreview::show (std::shared_ptr<audium::AudioTrack> track, const std::vector<double>& starts,
                                const Ghosts& newClips)
{
    const auto& items = track->getPlayListContainer()->getPlayListItems();
    if (starts.size() != items.size())
    {
        clear();
        return;
    }

    Offsets targets (items.size(), 0.0);
    auto any = false;
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto offset = starts[i] - items[i]->getAbsolutePosition (audium::clocks);
        if (std::abs (offset) > 1.0e-6)
        {
            targets[i] = offset;
            any = true;
        }
    }

    glideTo (track, any ? targets : Offsets(), newClips);
}

void PlayListDropPreview::clear()
{
    if (auto track = shownTrack.lock())
        glideTo (track, {}, {});
    else
        reset();
}

void PlayListDropPreview::glideTo (std::shared_ptr<audium::AudioTrack> track, const Offsets& targets,
                                   const Ghosts& newClips)
{
    if (shownTrack.lock() != track)
    {
        reset();
        shownTrack = track;
    }

    const auto& items = track->getPlayListContainer()->getPlayListItems();
    std::vector<const audium::PlayListItem*> itemsNow;
    itemsNow.reserve (items.size());
    for (const auto& item : items)
        itemsNow.push_back (item.get());

    // a drag asks for the same again with every move of the mouse
    if (targets == shownTargets && itemsNow == shownItems && newClips == askedGhosts)
        return;
    shownTargets = targets;
    shownItems = itemsNow;

    // The clips to come. None asked for: those shown fade out where they
    // are. The regions that are shown already, also while they fade out: they
    // glide on to their new places and stay as visible as they are. Other
    // regions start unseen, at their places.
    if (newClips != askedGhosts)
    {
        askedGhosts = newClips;
        if (newClips.empty())
        {
            ghostTarget = 0.0;
        }
        else
        {
            const auto sameRegions = std::equal (ghosts.begin(), ghosts.end(), newClips.begin(), newClips.end(),
                                                 [] (const GhostClip& shown, const PlayListDropGhost& asked)
                                                 {
                                                     return shown.region == asked.region;
                                                 });
            if (! sameRegions)
            {
                ghosts.clear();
                for (const auto& asked : newClips)
                    ghosts.push_back ({ asked.region, asked.lengthClocks,
                                        asked.startClocks, asked.startClocks, asked.startClocks });
                ghostShown = 0.0;
            }

            for (size_t k = 0; k < ghosts.size(); ++k)
            {
                ghosts[k].length = newClips[k].lengthClocks;
                ghosts[k].target = newClips[k].startClocks;
            }
            ghostTarget = 1.0;
        }
    }

    ghostFrom = ghostShown;
    for (auto& ghost : ghosts)
        ghost.from = ghost.shown;

    // where the clips the preview has moved already are shown now, by
    // their index in the play list as it is
    std::vector<double> shownNow (items.size(), 0.0);
    for (const auto& clip : clips)
    {
        const auto index = static_cast<size_t> (clip.index);
        if (clip.index >= 0 && index < items.size() && items[index] == clip.item.lock())
            shownNow[index] = clip.shown;
    }

    // every clip glides on from there: to its new place or back
    clips.clear();
    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto target = i < targets.size() ? targets[i] : 0.0;
        if (shownNow[i] != 0.0 || target != 0.0)
            clips.push_back ({ items[i], static_cast<int> (i), shownNow[i], target, shownNow[i] });
    }

    if (clips.empty() && ghosts.empty())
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

    ghostShown = ghostTarget;
    for (auto& ghost : ghosts)
        ghost.shown = ghost.target;
    if (ghostTarget == 0.0)
        ghosts.clear();

    // the lane keeps the offsets until it lays its clips out for the play
    // list as it is after the drop; dropping them now would show the clips
    // at their old places for a moment. The clips to come stay as long:
    // the real ones take their place then.
    pushToLane (true);

    clearState();
    shownTrack.reset();
}

void PlayListDropPreview::reset()
{
    stopTimer();
    clearState();
    pushToLane();
    shownTrack.reset();
}

void PlayListDropPreview::clearState()
{
    clips.clear();
    ghosts.clear();
    askedGhosts.clear();
    ghostFrom = ghostTarget = ghostShown = 0.0;
    shownTargets.clear();
    shownItems.clear();
}

void PlayListDropPreview::timerCallback()
{
    const auto elapsed = juce::Time::getMillisecondCounterHiRes() - glideStartMs;
    const auto progress = juce::jlimit (0.0, 1.0, elapsed / glideMs);
    const auto eased = 1.0 - std::pow (1.0 - progress, 3.0);   // cubic ease-out

    for (auto& clip : clips)
        clip.shown = clip.from + (clip.target - clip.from) * eased;

    ghostShown = ghostFrom + (ghostTarget - ghostFrom) * eased;
    for (auto& ghost : ghosts)
        ghost.shown = ghost.from + (ghost.target - ghost.from) * eased;

    if (progress >= 1.0)
    {
        stopTimer();
        std::erase_if (clips, [] (const Clip& clip) { return clip.target == 0.0; });
        if (ghostTarget == 0.0)
            ghosts.clear();
    }

    pushToLane();

    if (clips.empty() && ghosts.empty())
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

    // A clip is known by its index of when the glide began. One that is
    // gone since, or stands elsewhere in the play list (a delete or an undo
    // during the glide), is left out: the lane lays the clips out anew then.
    const auto& items = track->getPlayListContainer()->getPlayListItems();
    std::vector<float> offsets;
    for (const auto& clip : clips)
    {
        const auto index = static_cast<size_t> (clip.index);
        if (clip.index < 0 || index >= items.size() || items[index] != clip.item.lock())
            continue;

        if (offsets.empty())
            offsets.resize (items.size(), 0.0f);

        // whole pixels: the clip's picture is not drawn anew to be moved
        offsets[index] = static_cast<float> (std::round (zoomHandler->clocksToX (clip.shown)));
    }

    lane->setItemOffsets (std::move (offsets), endAtNextLayout);
    Ghosts shownGhosts;
    for (const auto& ghost : ghosts)
        shownGhosts.push_back ({ ghost.region, ghost.shown, ghost.length });

    lane->setDropGhosts (std::move (shownGhosts), static_cast<float> (ghostShown), endAtNextLayout);
}
