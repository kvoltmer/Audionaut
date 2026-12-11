//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <JuceHeader.h>

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/PlayListLayout.h"
#include "Interface/Handlers/ZoomHandler.h"

namespace audium { class AudioRegion; }

/**
 * A clip shown in a lane before the drop that makes it (see
 * PlayListDropPreview): where it would start and how long it would be, in
 * clocks, and what it is made of. That is a region, or audio files dragged
 * in from outside that are no part of the project yet.
 */
struct PlayListDropGhost
{
    std::shared_ptr<audium::AudioRegion> region;
    double startClocks = 0.0;
    double lengthClocks = 0.0;

    /// Without a region: a channel of a file for each channel row from the
    /// first on, as a drop of files lays them out, ...
    struct FileChannel
    {
        juce::File file;
        int sourceChannel = 0;

        bool operator== (const FileChannel&) const = default;
    };
    std::vector<FileChannel> fileChannels;
    /// ... the length in seconds the clip shows of them, and its name.
    double fileSeconds = 0.0;
    juce::String name;

    bool operator== (const PlayListDropGhost&) const = default;

    /// Regions as the clips a drop at a position makes of them: one behind
    /// the other from `startClocks`, in the order given.
    static std::vector<PlayListDropGhost> ofRegions (const std::vector<std::shared_ptr<audium::AudioRegion>>& regions,
                                                     double startClocks);
    /// A clip as its copy or itself at another place: as long as it is on
    /// the timeline.
    static PlayListDropGhost ofItem (const audium::PlayListItem& item, double startClocks);
    /// Where the last of them ends (`fallback` for none).
    static double endOf (const std::vector<PlayListDropGhost>& ghosts, double fallback);
    /// The clocks a clip of this many seconds covers from `startClocks`, at
    /// the tempo of the timeline.
    static double clocksOfSeconds (const ZoomHandler& zoomHandler, double startClocks, double seconds);
};

namespace audium { class AudioResourceContainer; class AudioThumbnail; }

/**
 * @brief Audio files dragged in from outside, as the clips a drop makes of
 *        them: a clip for each file, one behind the other on one track -
 *        or, with the command key held, each on a track of its own, all
 *        from the same start. Dropped onto a clip without that key they
 *        are one clip's further channels, a row for each channel of each
 *        file (AudioTrackContainer::importAudioFiles).
 *
 * Reading them opens every file, so it is done once per drag and not by
 * every lane the drag crosses, and a few files at a time: a drag of many
 * files does not hold the mouse up, and the clips to come appear as they
 * are read. The first file is read at once. The thumbnails are held, so they go on loading
 * while the drag hovers. With the drop all of it is forgotten, and so it
 * is when nobody asked for a minute: the drag ended elsewhere.
 */
class DraggedAudioFiles : private juce::Timer
{
public:
    DraggedAudioFiles() = default;
    ~DraggedAudioFiles() override { stopTimer(); }

    /// The one of the window `inside` is in, or nullptr.
    static DraggedAudioFiles* of (juce::Component& inside);

    /// All of the files as one clip, as long as the first and named after
    /// it, without its place; no file channels when none of the files can
    /// be read as audio.
    const PlayListDropGhost& asClip (const juce::StringArray& files, audium::AudioResourceContainer& resources);

    /// The same at a place of the timeline, as long as the first file is there.
    PlayListDropGhost asClipAt (const juce::StringArray& files, audium::AudioResourceContainer& resources,
                                const ZoomHandler& zoomHandler, double startClocks);

    /// The files read so far as a clip each, one behind the other from
    /// `startClocks`. Reads nothing: asClip() or asClipAt() does.
    std::vector<PlayListDropGhost> asClipsInSequenceAt (const ZoomHandler& zoomHandler, double startClocks) const;

    /// The files read so far as a clip each, all of them from
    /// `startClocks`: each for a track of its own. Reads nothing either.
    std::vector<PlayListDropGhost> asClipsOnTracksAt (const ZoomHandler& zoomHandler, double startClocks) const;

    /// True while the key is held that gives each of several files a
    /// track of its own, instead of putting them one behind the other.
    /// Asked of the keyboard itself: a drag from another application
    /// brings no modifiers along.
    static bool onTracksEach();

    /// How a drop lays the files out: by that key a track each; without
    /// it one behind the other, or `onClip` (a clip under the drop takes
    /// them all as channels). The key as the files were last shown by
    /// (whileHovering), not as it is now: the drop makes what the drag
    /// showed, also when the key went up or down with the mouse button.
    /// Asked of the keyboard only where nothing shows them.
    static audium::AudioTrackContainer::ImportPlacement placementAsShown (juce::Component& inside, bool onClip);

    /// Whoever shows the files under the drag says with every move how to
    /// show them again, and what of onTracksEach() it went by when it
    /// showed them: that is called when the key of onTracksEach() goes
    /// down or up while the mouse rests, which no drag reports.
    void whileHovering (bool shownOnTracksEach, std::function<void()> showAgain);
    void stopHovering();

    /// How many of the files last asked for are audio.
    int getNumAudioFiles() const { return numAudio; }

    void forget();

private:
    void timerCallback() override;

    juce::StringArray files;
    int numRead = 0;          // of the files, in their order
    int numAudio = 0;         // of those, the ones that are audio
    PlayListDropGhost clip;                     // all of them as one clip
    std::vector<PlayListDropGhost> fileClips;   // each of them as a clip, without its place
    std::vector<std::shared_ptr<audium::AudioThumbnail>> thumbnails;

    juce::uint32 lastAskedMs = 0;       // by asClip()
    std::function<void()> showAgain;    // see whileHovering()
    std::optional<bool> shownOnTracksEach;   // none: nobody shows them

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DraggedAudioFiles)
};

/**
 * @brief Shows in the arrangement what a drop onto a play list would do,
 *        before it is made: the clips glide to where they would end up,
 *        and regions that would become clips show as such, with their
 *        waveform, where they would go.
 *
 * Nothing of the project changes for it. The places come from the play
 * list's own rules (PlayListContainer::previewMove / previewInsert), and
 * the clips are moved on screen only: each clip box of the track's lane
 * gets a sideways offset (AudioTrackComponent::setItemOffsets), which the
 * lane's layout knows nothing of, and the clips to come are drawn over the
 * lane (AudioTrackComponent::setDropGhosts).
 *
 * It knows nothing of drag and drop either. Whoever takes the drop says
 * what it would be (showMove, showInsert), that it is off (clear) or that
 * it is about to be made (finish).
 */
class PlayListDropPreview : private juce::Timer
{
public:
    /// Finds the component of a track's lane, or nullptr while it has none
    /// (the track is scrolled out of view).
    using LaneFinder = std::function<juce::Component* (const audium::AudioTrack&)>;

    PlayListDropPreview (std::shared_ptr<ZoomHandler> zoomHandler, LaneFinder laneFinder);
    ~PlayListDropPreview() override;

    /// The item is dragged to another place of its play list;
    /// see PlayListContainer::movePlayListItem().
    void showMove (std::shared_ptr<audium::AudioTrack> track,
                   int sourceIndex, audium::PlayListPlace place, int itemIndex);

    /// These regions are dragged into the play list;
    /// see AudioTrack::dropSelectedAudioRegions().
    void showInsert (std::shared_ptr<audium::AudioTrack> track,
                     const std::vector<std::shared_ptr<audium::AudioRegion>>& regions,
                     audium::PlayListPlace place, int itemIndex);

    /// The drag left: the clips glide back.
    void clear();

    /// Files dragged over the arrangement; the lanes share what was read of them.
    DraggedAudioFiles& getDraggedFiles() { return draggedFiles; }

    /// The drop is made next: the clips go to where the preview has them
    /// at once, and the lane lays them out anew when the play list changed.
    void finish();

private:
    struct Clip
    {
        std::weak_ptr<audium::PlayListItem> item;
        int index = -1;        // its place in the play list when the glide began
        double from = 0.0;     // clocks the clip was off its place when the glide began
        double target = 0.0;   // clocks it is to be off its place
        double shown = 0.0;    // clocks it is off its place now
    };

    /// Clocks each item of the play list is to be off its place, by index;
    /// none at all: every clip at its place.
    using Offsets = std::vector<double>;

    /// The clips a drop would add; none for a move.
    using Ghosts = std::vector<PlayListDropGhost>;

    void show (std::shared_ptr<audium::AudioTrack> track, const std::vector<double>& starts, const Ghosts& ghosts);
    void glideTo (std::shared_ptr<audium::AudioTrack> track, const Offsets& targets, const Ghosts& ghosts);
    void pushToLane (bool endAtNextLayout = false);
    void reset();
    void clearState();   // what is shown and what was asked for; not of which track
    void timerCallback() override;

    std::shared_ptr<ZoomHandler> zoomHandler;
    LaneFinder laneFinder;

    std::weak_ptr<audium::AudioTrack> shownTrack;
    std::vector<Clip> clips;
    // what the last show asked for and of which clips, to tell a new one from it
    Offsets shownTargets;
    std::vector<const audium::PlayListItem*> shownItems;
    double glideStartMs = 0.0;

    DraggedAudioFiles draggedFiles;

    // A clip to come: it glides from place to place as the clips do while
    // the drag goes over the rows.
    struct GhostClip
    {
        std::shared_ptr<audium::AudioRegion> region;
        double length = 0.0;   // clocks
        double from = 0.0;     // its start (clocks) when the glide began
        double target = 0.0;   // where it is to start
        double shown = 0.0;    // where it is drawn now
    };

    // They fade in while the others glide out of their way, and out again
    // while those glide back. One opacity for all of them.
    std::vector<GhostClip> ghosts;   // as drawn now, also while they fade out
    Ghosts askedGhosts;              // what the last show asked for
    double ghostFrom = 0.0, ghostTarget = 0.0, ghostShown = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListDropPreview)
};

/**
 * @brief Implemented by the component that holds the arrangement and the
 *        play lists, so a play list row finds the preview among its
 *        parents without being handed it.
 */
class PlayListDropPreviewHost
{
public:
    virtual ~PlayListDropPreviewHost() = default;
    virtual PlayListDropPreview& getPlayListDropPreview() = 0;
};
