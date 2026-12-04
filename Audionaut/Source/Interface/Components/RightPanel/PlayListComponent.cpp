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
    return dragSourceDetails.localPosition.y > rowsBottom();
}

int PlayListComponent::rowsBottom() const
{
    return playListTableListBox->getY()   // below the header
         + playListTableListBox->getRowHeight() * playListTableListBoxModel->getNumRows();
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
        dropPreviewShown = false;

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
    // the drop is the same with every move of the mouse below the rows
    if (dropPreviewShown)
        return;
    dropPreviewShown = true;

    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().showInsert(audioTrack,
                                                  audioTrack->getSelectedAudioRegions(),
                                                  audium::PlayListPlace::afterItem,
                                                  audioTrack->getPlayListContainer()->getNumItems() - 1);
}

void PlayListComponent::clearDropPreview()
{
    dropPreviewShown = false;
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().clear();
}

void PlayListComponent::paint(juce::Graphics &g)
{
    if (itemDrag) {
        g.setColour(audioTrack->getViewState().getColour());
        g.fillRect(0, rowsBottom(), getWidth(), 3);
    }

}
