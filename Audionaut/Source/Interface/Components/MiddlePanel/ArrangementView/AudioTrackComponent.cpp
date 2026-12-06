//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <JuceHeader.h>
#include "AudioTrackComponent.h"
#include "Util/EngineAccess.h"
#include "Interface/Controls/AudioTrackListBox.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListItemComponent.h"
#include "Interface/ColourIds.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Interface/Handlers/SnapToGridHandler.h"
#include "Engine/Undo/UndoableContainerAction.h"
#include "Interface/Controls/RegionLabel.h"
#include "Interface/Controls/DraggerControl.h"
#include "Interface/Models/PlayListTableListBoxItem.h"

class AudioTrackComponent::ItemComponent  : public Component
{
public:
    ItemComponent (AudioTrackComponent& owner_) : owner (owner_) {}

    void update (const int newItem)
    {
        const auto rowHasChanged = (item != newItem);

        if (rowHasChanged)
        {
            repaint();

            if (rowHasChanged)
                item = newItem;
        }

        if (auto* m = owner.getModel())
        {
            auto* previous = customComponent.get();
            customComponent.reset (m->refreshComponentForItem (newItem, customComponent.release()));

            if (customComponent != nullptr)
            {
                addAndMakeVisible (customComponent.get());
                customComponent->setBounds (getLocalBounds());

                // a freshly created component can only be wired up once it has
                // a parent - updateUI uses the parent as the drag target
                if (customComponent.get() != previous)
                    if (auto* playListItemComponent = dynamic_cast<PlayListItemComponent*>(customComponent.get()))
                        playListItemComponent->updateUI (playListItemComponent->getPlayListItem());

                setFocusContainerType (FocusContainerType::focusContainer);
            }
            else
            {
                setFocusContainerType (FocusContainerType::none);
            }
        }
    }

    AudioTrackComponent& owner;
    std::unique_ptr<Component> customComponent;
    int item = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ItemComponent)
};

void AudioTrackComponent::refreshComponent (std::shared_ptr<audium::AudioTrack> track, bool forceRebuildComponents)
{
    if (audioTrack != track) {
        audioTrack = track;
        model->setAudioTrack(track);
        forceRebuildComponents = true;
        itemOffsets.clear();   // they were for the other track's clips
        previewGhosts = {};
        draggedGhosts = {};
        draggedRegions.reset();   // their order is by the other track's ids
        draggedSelection.clear();
        dropTargetIndex = -1;
    }
    
    updateContents(forceRebuildComponents);
}


void AudioTrackComponent::updateContents(bool forceRebuildComponents)
{
    if (forceRebuildComponents) {
        itemComponents.clear();
        removeAllChildren();
        // the overlay survives the rebuild (owned by us) but was detached
        addAndMakeVisible(fadeOverlay.get());
    }

    const size_t numNeeded = (model != nullptr) ? model->getNumRows() : 0;
    itemComponents.resize (jmin (numNeeded, itemComponents.size()));
    while (numNeeded > itemComponents.size())
    {
        itemComponents.emplace_back (new ItemComponent (*this));
        addAndMakeVisible (*itemComponents.back());
    }
        
    // clips outside the visible range are hidden and not refreshed; scrolling or
    // zooming re-enters here, so they catch up when they come back on screen
    const auto visibleRange = zoomHandler->getVisibleRange();

    for (auto item = 0; item < itemComponents.size(); ++item) {

        if (auto itemComp = dynamic_cast<ItemComponent*>(itemComponents[item].get())) {

            auto range = model->getRangeForItem(item);

            const auto onScreen = visibleRange.isEmpty() || range.intersects(visibleRange);
            itemComp->setVisible(onScreen);
            if (!onScreen)
                continue;

            juce::Rectangle<double> rect_tmp(range.getStart(),
                                             getLocalBounds().getY(),
                                             range.getLength(),
                                             getLocalBounds().getHeight());
            itemComp->setBounds(rect_tmp.getSmallestIntegerContainer());
            itemComp->update (item);
        }
    }

    // offsets shown for a change that has been made now end here: the
    // clips are laid out where it put them
    if (itemOffsetsEndAtNextLayout) {
        itemOffsetsEndAtNextLayout = false;
        itemOffsets.clear();
    }
    applyItemOffsets();

    // and so do the clips shown for it: the real ones are there
    for (auto* list : { &previewGhosts, &draggedGhosts })
        if (list->endAtNextLayout)
            *list = {};

    // keep the fade overlay above every clip (including ones just added)
    // and refreshed on zoom/scroll/clip-move relayouts
    fadeOverlay->setBounds(getLocalBounds());
    fadeOverlay->toFront(false);
    fadeOverlay->repaint();
}

void AudioTrackComponent::setItemOffsets(std::vector<float> offsets, bool endAtNextLayout)
{
    itemOffsets = std::move(offsets);
    itemOffsetsEndAtNextLayout = endAtNextLayout;
    applyItemOffsets();
    fadeOverlay->repaint();   // it draws beside the clips, where they are shown
}

void AudioTrackComponent::setGhosts(GhostList& list, std::vector<PlayListDropGhost> ghosts, float opacity, bool endAtNextLayout)
{
    if (ghosts == list.ghosts && opacity == list.opacity && endAtNextLayout == list.endAtNextLayout)
        return;

    list.ghosts = std::move(ghosts);
    list.opacity = opacity;
    list.endAtNextLayout = endAtNextLayout;
    fadeOverlay->repaint();
}

void AudioTrackComponent::setDropGhosts(std::vector<PlayListDropGhost> ghosts, float opacity, bool endAtNextLayout)
{
    setGhosts(previewGhosts, std::move(ghosts), opacity, endAtNextLayout);
}

void AudioTrackComponent::setDraggedGhosts(std::vector<PlayListDropGhost> ghosts)
{
    setGhosts(draggedGhosts, std::move(ghosts), 1.0f, false);
}

void AudioTrackComponent::keepDraggedGhostsUntilLayout()
{
    setGhosts(draggedGhosts, std::vector<PlayListDropGhost>(draggedGhosts.ghosts), 1.0f, true);
}

void AudioTrackComponent::setDropTarget(int itemIndex, const juce::String& label)
{
    if (itemIndex == dropTargetIndex && label == dropTargetLabel)
        return;

    dropTargetIndex = itemIndex;
    dropTargetLabel = label;
    fadeOverlay->repaint();
}

void AudioTrackComponent::applyItemOffsets()
{
    // a transform, not other bounds: the bounds are the layout's, and the
    // waveform takes the audio it draws from them
    for (size_t i = 0; i < itemComponents.size(); ++i) {
        const auto offset = i < itemOffsets.size() ? itemOffsets[i] : 0.0f;
        const auto transform = offset != 0.0f ? juce::AffineTransform::translation(offset, 0.0f)
                                              : juce::AffineTransform();
        if (itemComponents[i]->getTransform() != transform)
            itemComponents[i]->setTransform(transform);
    }
}

void AudioTrackComponent::resized()
{
    fadeOverlay->setBounds(getLocalBounds());
}

juce::Range<double> AudioTrackComponent::getItemXRange(int index) const
{
    if (index >= 0 && index < static_cast<int>(itemComponents.size())) {
        if (auto* itemComp = itemComponents[static_cast<size_t>(index)].get()) {
            if (itemComp->isVisible())
                return itemComp->getBounds().toDouble().getHorizontalRange();
        }
    }

    return model->getRangeForItem(index);
}

bool AudioTrackComponent::isInterestedInDragSource (const SourceDetails &dragSourceDetails)
{
    if (auto playListItemComp = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get())) {
        return true;
    }

    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    return false;
}

void AudioTrackComponent::itemDragEnter (const SourceDetails &dragSourceDetails)
{
    if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get())) {
        // (the clip may be gone since the drag began)
        auto item = playListItemComponent->getPlayListItem();
        if (item != nullptr && item->getRegion()->getAudioTrack() == audioTrack) {
            externalDragAndDrop = false; // source details match this track -> no highlight!
        }
        else {
            externalDragAndDrop = true;
        }
    }
    else {
        externalDragAndDrop = true;
    }
    
}

void AudioTrackComponent::itemDragMove (const SourceDetails &dragSourceDetails)
{
    auto x = dragSourceDetails.localPosition.x;
    auto length = 0.01;
    std::optional<double> snappedStart;   // of a clip to come: the grid lines go by it

    // Regions of the region list: they are shown as the clips the drop
    // would make of them, one behind the other from the snapped position
    // (AudioTrack::dropSelectedAudioRegions).
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
    {
        auto pos = zoomHandler->xToClocks(x);
        zoomHandler->snapToGrid(pos);

        // put in order once, and again only for another selection
        auto selection = audioTrack->getSelectedAudioRegions();
        if (! draggedRegions.has_value() || selection != draggedSelection)
        {
            draggedRegions = audioTrack->getSelectedAudioRegionsById();
            draggedSelection = std::move(selection);
        }

        auto ghosts = PlayListDropGhost::ofRegions(*draggedRegions, pos);
        if (! ghosts.empty()) {
            length = PlayListDropGhost::endOf(ghosts, pos) - pos;
            snappedStart = pos;
        }
        setDraggedGhosts(std::move(ghosts));
    }
    // A row of the play list: the drop puts a copy of its clip here
    // (AudioTrack::dropPlayListItem), as long as the clip is on the timeline.
    else if (auto* row = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()))
    {
        std::vector<PlayListDropGhost> ghosts;
        if (auto item = row->getPlayListItem())
        {
            auto pos = zoomHandler->xToClocks(x);
            zoomHandler->snapToGrid(pos);

            ghosts.push_back(PlayListDropGhost::ofItem(*item, pos));
            length = ghosts.back().lengthClocks;
            snappedStart = pos;
        }
        setDraggedGhosts(std::move(ghosts));
    }
    // Files of the file tree: shown as files dragged in from outside are.
    else if (auto* tree = dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get()))
    {
        StringArray filenames;
        for (auto i = 0; i < tree->getNumSelectedFiles(); i++)
            filenames.add (tree->getSelectedFile(i).getFullPathName());
        fileDragMove(filenames, x, dragSourceDetails.localPosition.y);
        return;
    }

    if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get()))
    {
        // apply x offset
        x -= playListItemComponent->getDraggerControl()->mouseDownOffset.getX();
        if (playListItemComponent->getPlayListItem() != nullptr)
        {
            // the timeline extent - a re-pitched clip is longer or shorter
            // than its source window
            length = playListItemComponent->getPlayListItem()->getDurationTime(audium::clocks);
        }
    }
    
    auto start = snappedStart.value_or(zoomHandler->xToClocks(x));
    auto end = start + length;
    Range<double> rangeInClocks(start, end);
    
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackComponent::itemDragExit (const SourceDetails &dragSourceDetails)
{
    zoomHandler->getSnapToGridHandler()->clearRange();
    if (auto* dragged = DraggedAudioFiles::of(*this))
        dragged->stopHovering();   // files of the file tree
    setDropTarget(-1);
    setDraggedGhosts({});
    setTracksToCome({});   // of further files of the file tree
    draggedRegions.reset();
    draggedSelection.clear();   // not held past the drag: a region keeps its track alive
    externalDragAndDrop = false;
    repaint();
}

void AudioTrackComponent::fileDragMove (const StringArray& files, int x, int y)
{
    // The grid lines go by where the drop goes: the snapped position, and
    // the end of the clip to come where there is one. (The base class
    // lights them at the mouse.)
    auto pos = zoomHandler->xToClocks(x);
    zoomHandler->snapToGrid(pos);
    auto length = 0.01;

    auto* dragged = DraggedAudioFiles::of(*this);
    if (dragged == nullptr)
    {
        zoomHandler->getSnapToGridHandler()->publishRange({ pos, pos + length });
        return;
    }

    // read once per drag, for all lanes
    const auto draggedFilesGhost = dragged->asClipAt(files, *audiumEngine->getAudioResourceContainer(), *zoomHandler, pos);

    // With the command key this track takes the first file only, and
    // each of the others gets a track of its own at the end of the list:
    // the list shows those.
    const auto onTracksEach = DraggedAudioFiles::onTracksEach();
    auto filesOnTracks = onTracksEach ? dragged->asClipsOnTracksAt(*zoomHandler, pos) : std::vector<PlayListDropGhost>();
    const auto forThisTrack = onTracksEach && ! filesOnTracks.empty() ? filesOnTracks.front() : draggedFilesGhost;

    // On a clip the files become further channels of it, and no clip is
    // made: that clip is marked, with what it gets.
    std::vector<PlayListDropGhost> ghosts;
    auto playList = audioTrack->getPlayListContainer();
    auto* clipUnderDrop = playList->itemAtAbsolutePosition(pos, audium::clocks);

    if (forThisTrack.fileChannels.empty() || clipUnderDrop == nullptr)
    {
        setDropTarget(-1);
    }
    else
    {
        const auto numChannels = static_cast<int>(forThisTrack.fileChannels.size());
        auto label = "+ " + juce::String(numChannels) + (numChannels == 1 ? " channel: " : " channels: ")
                   + forThisTrack.name;
        if (! onTracksEach && dragged->getNumAudioFiles() > 1)
            label += ", ...";
        setDropTarget(playList->getPlayListItemIndex(clipUnderDrop), label);
    }

    // On empty timeline: a clip for each file, one behind the other, or
    // with the command key the first file's clip.
    if (! forThisTrack.fileChannels.empty() && clipUnderDrop == nullptr)
    {
        if (onTracksEach)
            ghosts.push_back(forThisTrack);
        else
            ghosts = dragged->asClipsInSequenceAt(*zoomHandler, pos);
    }
    length = PlayListDropGhost::endOf(ghosts, pos + length) - pos;

    std::vector<std::vector<PlayListDropGhost>> tracksToCome;
    for (size_t index = 1; index < filesOnTracks.size(); ++index)
        tracksToCome.push_back({ filesOnTracks[index] });
    length = PlayListDropGhost::endOf(filesOnTracks, pos + length) - pos;
    setTracksToCome(std::move(tracksToCome));
    dragged->whileHovering(onTracksEach, [safeThis = juce::Component::SafePointer<AudioTrackComponent>(this), files, x, y]
    {
        if (safeThis != nullptr)
            safeThis->fileDragMove(files, x, y);
    });
    setDraggedGhosts(std::move(ghosts));

    zoomHandler->getSnapToGridHandler()->publishRange({ pos, pos + length });
}

void AudioTrackComponent::setTracksToCome (std::vector<std::vector<PlayListDropGhost>> tracks)
{
    // Only its own are the lane's to take away: the list may be showing
    // those of a drop until their rows are there, or of a drag below the
    // last track.
    const auto shows = ! tracks.empty();
    if (shows || showsTracksToCome)
        if (auto* list = findParentComponentOfClass<AudioTrackListBox>())
            list->showTracksToCome(std::move(tracks));   // none hides them
    showsTracksToCome = shows;
}

void AudioTrackComponent::fileDragExit (const juce::StringArray& files)
{
    // the files stay read for the next lane (see DraggedAudioFiles)
    if (auto* dragged = DraggedAudioFiles::of(*this))
        dragged->stopHovering();
    setDraggedGhosts({});
    setDropTarget(-1);
    setTracksToCome({});
    AudioTrackBaseComponent::fileDragExit(files);
}

void AudioTrackComponent::filesDropped (const juce::StringArray& filenames, int mouseX, int mouseY)
{
    // the clip to come stays until the lane has laid the real one out;
    // where the drop makes none, the next layout takes it away as well
    keepDraggedGhostsUntilLayout();
    setDropTarget(-1);
    if (auto* dragged = DraggedAudioFiles::of(*this))
        dragged->forget();

    // the tracks to come of the further files (with the command key)
    // stay until the list has their rows
    juce::Component::SafePointer<AudioTrackListBox> list (findParentComponentOfClass<AudioTrackListBox>());
    if (list != nullptr)
        list->keepTracksToComeUntilRowsChange();
    showsTracksToCome = false;   // the list's to end now
    auto& tracks = audioTrack->getAudioTrackContainer();
    const auto tracksBefore = tracks.getNumItems();

    const auto clipsBefore = audioTrack->getPlayListContainer()->getPlayListItems().size();
    AudioTrackBaseComponent::filesDropped(filenames, mouseX, mouseY);

    // no clip came of it (the files could not be opened): nothing to wait for
    if (audioTrack->getPlayListContainer()->getPlayListItems().size() == clipsBefore)
        setDraggedGhosts({});
    if (list != nullptr && tracks.getNumItems() == tracksBefore)
        list->hideTracksToCome();
}

void AudioTrackComponent::itemDropped (const SourceDetails &dragSourceDetails)
{
    // undo 
    auto action = std::make_unique<audium::UndoableContainerAction>(audioTrack->getAudioTrackContainer());
    
    auto x = dragSourceDetails.localPosition.x;
    
    // apply x offset
    if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get()))
        x -= playListItemComponent->getDraggerControl()->mouseDownOffset.getX();
        
    auto pos = zoomHandler->xToClocks(x);
    zoomHandler->snapToGrid(pos);
    
    bool success = false;
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr) {
        // the clips to come stay until the lane has laid the real ones out
        keepDraggedGhostsUntilLayout();
        success = audioTrack->dropSelectedAudioRegions(pos, audium::clocks);
        if (! success)
            setDraggedGhosts({});
    }
    else if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get())) {
        // the clip may be gone since the drag began: nothing to drop then
        if (auto item = playListItemComponent->getPlayListItem()) {
            audioTrack->dropPlayListItem(item, pos, audium::clocks);
            success = true;
        }
    }
    else if (auto playListTableListBoxItem = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get())) {
        // the row's clip may be gone since the drag began (an undo, an
        // edit from outside): nothing to drop then
        if (auto item = playListTableListBoxItem->getPlayListItem()) {
            // the clip to come stays until the lane has laid the real one out
            keepDraggedGhostsUntilLayout();
            audioTrack->dropPlayListItem(item, pos, audium::clocks, true);
            success = true;
        }
        else {
            setDraggedGhosts({});
        }
    }
    else if (auto tree = dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get())) {
        StringArray filenames;
        for (auto i = 0; i < tree->getNumSelectedFiles(); i++) {
            filenames.add (tree->getSelectedFile(i).getFullPathName());
        }
        // as files from outside: the clips to come stay until the lane has
        // laid the real ones out
        keepDraggedGhostsUntilLayout();
        setDropTarget(-1);
        if (auto* dragged = DraggedAudioFiles::of(*this))
            dragged->forget();

        juce::Component::SafePointer<AudioTrackListBox> list (findParentComponentOfClass<AudioTrackListBox>());
        if (list != nullptr)
            list->keepTracksToComeUntilRowsChange();
        showsTracksToCome = false;   // the list's to end now
        const auto tracksBefore = audioTrack->getAudioTrackContainer().getNumItems();

        const auto clipsBefore = audioTrack->getPlayListContainer()->getPlayListItems().size();
        filesDropped(filenames, pos, false);
        if (audioTrack->getPlayListContainer()->getPlayListItems().size() == clipsBefore)
            setDraggedGhosts({});
        if (list != nullptr && audioTrack->getAudioTrackContainer().getNumItems() == tracksBefore)
            list->hideTracksToCome();
        success = true;
    }
    
    if (success) {
        action->storeNewState();
        auto undoManager = audioTrack->getAudioTrackContainer().getUndoManager();
        undoManager->perform(action.release(), "item dropped");
        undoManager->beginNewTransaction();
    }

    zoomHandler->getSnapToGridHandler()->clearRange();
    draggedRegions.reset();
    draggedSelection.clear();   // not held past the drag: a region keeps its track alive
    externalDragAndDrop = false;
    repaint();
}

