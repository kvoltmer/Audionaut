//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include <memory>

#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Controls/RegionSelector.h"
#include "Interface/Components/MiddlePanel/AudioTrackBaseComponent.h"
#include "Interface/Models/ArrangementModel.h"
#include "Interface/Views/ClipFadeOverlay.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListDropPreview.h"

using namespace juce;

class AudioTrack;
class PlayListContainer;
class PlayListItemComponent;






//==============================================================================
/*
 
 Display an audio track as part of AudioTrackListBoxModel (playlist items on timeline).
 
 */
class AudioTrackComponent : public AudioTrackBaseComponent, public juce::DragAndDropTarget
{
public:
        
    AudioTrackComponent (std::shared_ptr<audium::AudioTrack> track,
                               std::shared_ptr<audium::AudiumEngine> audiumEngine,
                               std::shared_ptr<ZoomHandler> zoomHandler,
                               std::shared_ptr<RegionSelector> regionSelector) :
        AudioTrackBaseComponent(track, audiumEngine, zoomHandler, regionSelector)
    {
        model.reset(new ArrangementModel(audiumEngine, track, regionSelector, zoomHandler));

        // lane-wide layer above all clips: outside-the-clip fade ramps and
        // the lane-parented fade handles
        fadeOverlay = std::make_unique<ClipFadeOverlay>(track, audiumEngine, zoomHandler);
        addAndMakeVisible(fadeOverlay.get());

        refreshComponent(track);
    }
    
    void refreshComponent (std::shared_ptr<audium::AudioTrack> audioTrack, bool forceRebuildComponents = false) override;
    
    void updateContents(bool forceRebuildComponents = false);
    
    void resized() override;
    
    
    /// Drag n Drop:
    bool isInterestedInDragSource (const SourceDetails &dragSourceDetails) override;
    void itemDragEnter (const SourceDetails &dragSourceDetails) override;
    void itemDragMove (const SourceDetails &dragSourceDetails) override;
    void itemDragExit (const SourceDetails &dragSourceDetails) override;
    void itemDropped (const SourceDetails &dragSourceDetails) override;
    bool shouldDrawDragImageWhenOver () override { return true; }

    /// Files dragged in from outside: shown as the clip the drop makes of
    /// them, with their waveforms as they load.
    void fileDragMove (const StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& filenames, int mouseX, int mouseY) override;
    // the drop at a position, which the override above would hide
    using AudioTrackBaseComponent::filesDropped;
    
    ArrangementModel* getModel() const { return model.get(); }

    ClipFadeOverlay* getFadeOverlay() const { return fadeOverlay.get(); }

    /** The laid-out clip rect's x-range for a playlist item, in lane
        coordinates. The clip components carry integer bounds - anything
        drawn relative to a clip must use these, not a fresh clocksToX,
        or the two round differently and jitter against each other while
        zooming. Falls back to the ideal range for culled items. */
    juce::Range<double> getItemXRange(int index) const;

    /** Shows the clips moved sideways by these pixels, by play list index
        (none: every clip at its place), without laying them out anew: the
        layout and what the clips draw stay as they are. For a preview of a
        change that is not made yet (see PlayListDropPreview).
        With endAtNextLayout the offsets last until the lane lays out its
        clips the next time, which is when the change was made. */
    void setItemOffsets(std::vector<float> offsets, bool endAtNextLayout = false);

    /** The pixels a clip is shown off its laid-out place (getItemXRange),
        0 without a preview. What is drawn beside a clip moves by this. */
    float getItemOffset(int index) const
    {
        return index >= 0 && index < static_cast<int>(itemOffsets.size()) ? itemOffsets[static_cast<size_t>(index)] : 0.0f;
    }

    /** Shows these regions as the clips a drop would add, at this opacity
        (0: none shown); the overlay above the clips draws them. For the
        same preview as setItemOffsets(), and ending as those do. They are
        the preview's alone: what is dragged over the lane itself has its
        own (getDraggedGhosts), so neither takes the other's away. */
    void setDropGhosts(std::vector<PlayListDropGhost> ghosts, float opacity, bool endAtNextLayout = false);

    /** The clips to come of a drag over this lane, set by its own drag
        handlers and shown in full. */
    const std::vector<PlayListDropGhost>& getDraggedGhosts() const { return draggedGhosts.ghosts; }
    /** Marks the clip with this play list index as the one a drop goes
        into, with a line saying what it gets (-1: none marked). Files
        dropped on a clip make no clip: they become further channels of it. */
    void setDropTarget(int itemIndex, const juce::String& label = {});
    int getDropTargetIndex() const { return dropTargetIndex; }
    const juce::String& getDropTargetLabel() const { return dropTargetLabel; }

    const std::vector<PlayListDropGhost>& getDropGhosts() const { return previewGhosts.ghosts; }
    float getDropGhostOpacity() const { return previewGhosts.ghosts.empty() ? 0.0f : previewGhosts.opacity; }

private:
    class ItemComponent;


    std::unique_ptr<ArrangementModel> model;

    std::vector<std::unique_ptr<juce::Component>> itemComponents;

    void applyItemOffsets();
    std::vector<float> itemOffsets;         // see setItemOffsets()
    bool itemOffsetsEndAtNextLayout = false;

    // Clips to come, how visible they are, and whether they end with the
    // lane's next layout: then the drop was made and the real clips are there.
    struct GhostList
    {
        std::vector<PlayListDropGhost> ghosts;
        float opacity = 0.0f;
        bool endAtNextLayout = false;
    };
    void setGhosts(GhostList& list, std::vector<PlayListDropGhost> ghosts, float opacity, bool endAtNextLayout);

    GhostList previewGhosts;   // see setDropGhosts()
    GhostList draggedGhosts;   // see getDraggedGhosts()

    /// The tracks the further files of a drag over this lane get, shown
    /// by the track list below its last track; none takes them away.
    void setTracksToCome (std::vector<std::vector<PlayListDropGhost>> tracks);
    bool showsTracksToCome = false;   // this lane has the list show some

    /// One file of a drag as this lane takes it: the clip to come on
    /// empty timeline, or the clip under it marked with what it gets
    /// (`more`: further files go into it as well).
    void showFileToCome (const PlayListDropGhost& file, bool more = false);
    /// The lanes below this one that show a file each of the drag over
    /// this one (a track for each file): theirs are this lane's to end.
    std::vector<juce::Component::SafePointer<AudioTrackComponent>> lanesBelowWithFiles;
    void setFilesOnLanesBelow (const std::vector<PlayListDropGhost>& files);
    void keepFilesOnLanesBelowUntilLayout();   // a drop of what they show is made next
    void setDraggedGhosts(std::vector<PlayListDropGhost> ghosts);
    void keepDraggedGhostsUntilLayout();   // a drop of what they show is made next

    int dropTargetIndex = -1;                    // see setDropTarget()
    juce::String dropTargetLabel;

    // The selected regions in the order a drop here places them, read when
    // a drag of regions comes over the lane and not with every move of it.
    std::optional<std::vector<std::shared_ptr<audium::AudioRegion>>> draggedRegions;
    std::vector<std::shared_ptr<audium::AudioRegion>> draggedSelection;   // the selection that order is of

    std::unique_ptr<ClipFadeOverlay> fadeOverlay;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioTrackComponent)
    
};


