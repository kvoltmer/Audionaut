//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "PlayListComponent.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Interface/Controls/RegionLabel.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListDropPreview.h"


bool PlayListComponent::isInterestedInDragSource (const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;

    return false;
}

bool PlayListComponent::isBelowRows (const SourceDetails& dragSourceDetails) const
{
    auto height = playListTableListBox->getY();   // below the header
    height += playListTableListBox->getRowHeight() * playListTableListBoxModel->getNumRows();
    return dragSourceDetails.localPosition.y > height;
}

void PlayListComponent::itemDropped (const SourceDetails &dragSourceDetails)
{
    // the list below its rows takes the drop; the header does not
    if (! isBelowRows(dragSourceDetails)) {
        itemDrag = false;
        clearDropPreview();
        repaint();
        return;
    }

    auto action = std::make_unique<audium::UndoableContainerAction>(audioTrack->getAudioTrackContainer(), false);
    
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr) {
        
        // the clips to come are shown where the drop puts them until the
        // arrangement has laid the real ones out there
        if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
            host->getPlayListDropPreview().finish();

        // behind the last clip, as a drop onto the lower half of its row
        audioTrack->dropSelectedAudioRegions(audium::PlayListPlace::afterItem,
                                             audioTrack->getPlayListContainer()->getNumItems() - 1);
    }
    
    action->storeNewState();
    auto undoManager = audioTrack->getAudioTrackContainer().getUndoManager();
    undoManager->perform(action.release(), "Playlist modified");
    undoManager->beginNewTransaction();
    
    
    triggerAsyncUpdate();
    
    itemDrag = false;
    repaint();
}


void PlayListComponent::updateInsertLines(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    if ((dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr) &&
        isBelowRows(dragSourceDetails)) {
        itemDrag = true;
        showDropPreview();
    }
    else if (itemDrag) {
        // over the header: no drop there
        itemDrag = false;
        clearDropPreview();
    }

    repaint();
}

void PlayListComponent::showDropPreview()
{
    // the same again with every move of the mouse; the preview tells
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().showInsert(audioTrack,
                                                  audioTrack->getSelectedAudioRegions(),
                                                  audium::PlayListPlace::afterItem,
                                                  audioTrack->getPlayListContainer()->getNumItems() - 1);
}

void PlayListComponent::clearDropPreview()
{
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().clear();
}

void PlayListComponent::paint(juce::Graphics &g)
{
    if (itemDrag) {
        g.setColour(audioTrack->getViewState().getColour());
        auto height = playListTableListBox->getY();   // below the header
        height += playListTableListBox->getRowHeight() * playListTableListBoxModel->getNumRows();
        g.fillRect(0, height, getWidth(), 3);
    }

}
