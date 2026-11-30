//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "PlayListTableListBoxItem.h"
#include "PlayListTableListBoxModel.h"

#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/ActionMessages.h"
#include "Engine/Undo/UndoableContainerAction.h"


#include "Interface/Components/RightPanel/PlayListComponent.h"
#include "Interface/Components/RightPanel/PlayListContainerComponent.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListDropPreview.h"
#include "Interface/Controls/RegionLabel.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"

using namespace juce;

bool PlayListTableListBoxItem::isInterestedInDragSource (const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (auto item = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()))
    {
        if (item->getPlayListModel() == playListModel)
        {
            // return true if source details match this model
            return true;
        }
    }
    return false;
}

void PlayListTableListBoxItem::mouseDrag(const juce::MouseEvent&)
{
    if (isGapRow())
        return;   // there is nothing to drag

    if( juce::DragAndDropContainer* container = juce::DragAndDropContainer::findParentDragContainerFor(this))
    {
        container->startDragging("PlayListTableListBoxItem", this);
    }
}

bool PlayListTableListBoxItem::isGapRow() const
{
    return playListModel->getRow(rowNumber).isGap;
}

int PlayListTableListBoxItem::getItemIndex() const
{
    const auto row = playListModel->getRow(rowNumber);
    return row.isGap ? -1 : row.itemIndex;
}

audium::PlayListPlace PlayListTableListBoxItem::dropPlace(const SourceDetails& dragSourceDetails) const
{
    // The rows read as a sequence of clips and gaps, and a drop goes where
    // it is made: in front of or behind a clip row's clip - a gap next to
    // it keeps its width - or into a gap row's gap (see PlayListPlace).
    if (isGapRow())
        return audium::PlayListPlace::intoGapBeforeItem;

    return dragSourceDetails.localPosition.y < getHeight() / 2 ? audium::PlayListPlace::beforeItem
                                                               : audium::PlayListPlace::afterItem;
}

void PlayListTableListBoxItem::showDropPreview(const SourceDetails& dragSourceDetails)
{
    auto* host = findParentComponentOfClass<PlayListDropPreviewHost>();
    if (host == nullptr)
        return;

    // what itemDropped() would do with this drag, here
    auto& preview = host->getPlayListDropPreview();
    const auto row = playListModel->getRow(rowNumber);
    const auto track = playListModel->getAudioTrack();
    const auto place = dropPlace(dragSourceDetails);

    if (row.itemIndex < 0)
    {
        preview.clear();
    }
    else if (auto item = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()))
    {
        if (item->getItemIndex() >= 0)
            preview.showMove(track, item->getItemIndex(), place, row.itemIndex);
    }
    else if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
    {
        preview.showInsert(track, track->getSelectedAudioRegionLengths(), place, row.itemIndex);
    }
}

void PlayListTableListBoxItem::clearDropPreview()
{
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().clear();
}

void PlayListTableListBoxItem::finishDropPreview()
{
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().finish();
}

void PlayListTableListBoxItem::updateInsertLines(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    showDropPreview(dragSourceDetails);

    const auto row = playListModel->getRow(rowNumber);

    // a drop anywhere on a gap goes into the gap, so the whole row is the
    // target; the lines of the clip rows around it keep the gap
    if (row.isGap)
    {
        insertBefore = false;
        insertAfter = false;
        dropOnGap = true;
        repaint();
        return;
    }

    // a clip dragged over its own row is where it is
    if (auto item = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()))
    {
        if (row.itemIndex == item->getItemIndex())
        {
            repaint();
            return;
        }
    }
    
    if( dragSourceDetails.localPosition.y < getHeight() / 2 )
    {
        insertBefore = true;
        insertAfter = false;
    }
    else
    {
        insertAfter = true;
        insertBefore = false;
    }
    
    repaint();
}

void PlayListTableListBoxItem::itemDropped (const SourceDetails &dragSourceDetails)
{
    auto playListContainer = playListModel->getPlayListContainer();
    
    
    // Undo: store old state
    auto action = std::make_unique<audium::UndoableContainerAction>(playListModel->getAudioTrack()->getAudioTrackContainer());
    
    const auto row = playListModel->getRow(rowNumber);
    const auto place = dropPlace(dragSourceDetails);

    // the clips are shown where the drop puts them until the arrangement
    // has laid them out there
    finishDropPreview();
    
    bool modified = false;
    
    if (row.itemIndex < 0)
    {
        // a row the play list has no clip for (any more): nothing to drop on
    }
    else if (auto item = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()))
    {
        const auto sourceIndex = item->getItemIndex();
        if (sourceIndex >= 0)
            modified = playListContainer->movePlayListItem(sourceIndex, place, row.itemIndex);
    }
    else if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
    {
        playListModel->getAudioTrack()->dropSelectedAudioRegions(place, row.itemIndex);
        modified = true;
    }
    
    if (modified)
    {
        // Undo: store new state
        action->storeNewState();
        // oh dear
        auto undoManager = playListModel->getAudiumEngine()->getUndoManager();
        undoManager->perform(action.release(), "Playlist changed");
        undoManager->beginNewTransaction();
    }
    
    hideInsertLines();
}

void PlayListTableListBoxItem::drawLinearProgress (juce::Graphics& g, double progress)
{
    auto background = playListModel->listBox->findColour(audium::listBoxBackgroundColourId);
    background = selected ? background.brighter().brighter() : background;
    if (columnNumber == 1)
    {
        auto foreground = selected ? background.darker() : background.brighter();

        auto barBounds = getLocalBounds().toFloat();

        if (progress >= 0.0f && progress <= 1.0f)
        {
            barBounds.setWidth (barBounds.getWidth() * (float) progress);
            g.setColour (foreground);
            g.fillRoundedRectangle (barBounds, (float) 1.f);
        }
    }
}

void PlayListTableListBoxItem::paintGap(juce::Graphics& g)
{
    // a gap is an empty row; the table paints its selection behind it.
    // Only a drag hovering over it shows: the whole row takes the drop.
    if (dropOnGap)
    {
        g.setColour(playListModel->getAudioTrack()->getViewState().getColour());
        g.drawRect(getLocalBounds(), 2);
    }
}

void PlayListTableListBoxItem::paint(juce::Graphics& g)
{
    if (isGapRow()) {
        paintGap(g);
        return;
    }

    if (columnNumber == 1) {
        drawLinearProgress(g, progress);
    }

    auto container = playListModel->getAudioTrack()->getPlayListContainer();
    if (auto item = container->getPlayListItem(getItemIndex())) {
        juce::String text;
        auto groupColour = item->getRegion()->getAudioTrack()->getViewState().getColour();
        auto groupHighlightColour = groupColour.brighter().brighter();

        if (columnNumber == 1)
        {
            text = item->getRegion()->getName();
        }
        else if (columnNumber == 2)
        {
            text = "n/a";
        }

        g.setColour (selected ? groupHighlightColour : groupColour);
        g.setFont (13.0f);
        g.drawText (text, 4, 0, std::max(0, getWidth() - 6), getHeight(), juce::Justification::centredLeft, true);
        
        g.setColour(groupColour);
        if( insertAfter )
        {
            g.fillRect(0, getHeight()-3, getWidth(), 3);
        }
        else if( insertBefore )
        {
            g.fillRect(0, 0, getWidth(), 3);
        }
    }
}

void PlayListTableListBoxItem::mouseDown (const juce::MouseEvent& e)
{
    // a gap has no clip to select in the project, export or drag. The
    // row itself is selected by the table, so the gap can be deleted.
    if (isGapRow())
    {
        if (e.mods.isPopupMenu())
            return;

        auto track = playListModel->getAudioTrack();
        if (! e.mods.isAnyModifierKeyDown())
        {
            // a plain click selects this gap alone: no clips, and no gaps
            // of the other tracks' lists
            track->getAudioTrackContainer().getSelectionManager()->deselectAll();
            if (auto* lists = findParentComponentOfClass<PlayListContainerComponent>())
                lists->clearGapSelectionsExcept (playListModel->listBox->owner);
        }

        getParentComponent()->mouseDown(e);
        track->getAudioTrackContainer().sendActionMessage(audium::updateSelection);
        return;
    }

    if (e.mods.isPopupMenu())
        exportMenu.show (*this, getPlayListModel()->getAudiumEngine(), [this] { return getPlayListItem(); });
    
    auto track = playListModel->getAudioTrack();
    auto container = track->getPlayListContainer();

    if (auto item = container->getPlayListItem(getItemIndex())) {
        
        if (!e.mods.isAnyModifierKeyDown() && !item->isSelected()) {
            track->getAudioTrackContainer().getSelectionManager()->deselectAll();
        }
        else {
            auto objects = track->getAudioTrackContainer().getSelectionManager()->getSelectedObjects();
            for (auto object : objects) {
                if (auto item = dynamic_cast<audium::PlayListItem*>(object.get())) {
                    if (item->getRegion()->getAudioTrack() != track)
                        object->setSelected(false);
                }
            }
        }
        
        if (e.mods.isCommandDown() && item->isSelected()) {
            item->setSelected(false);
        }
        else {
            item->setSelected(true);
        }
        
    }
    
    // pass on the event to the model
    getParentComponent()->mouseDown(e);
        
        

    // update
    track->getAudioTrackContainer().sendActionMessage(audium::updateSelection);
}

void PlayListTableListBoxItem::mouseDoubleClick (const juce::MouseEvent&)
{
    if (isGapRow())
        return;

    auto track = playListModel->getAudioTrack();
    playListModel->getPlayListScheduler()->setCurrentPositionAtPlayListItemIndex(track, getItemIndex());
}

void PlayListTableListBoxItem::timerCallback()
{
    auto track = playListModel->getAudioTrack();
    auto itemPlaying = playListModel->getPlayListScheduler()->getPlayListItemIndexAtCurrentPosition(track);
    
    const auto itemIndex = getItemIndex();   // -1 for a gap row: it shows no progress
    auto theProgress = 0.0;
    if (itemIndex >= 0 && itemPlaying == itemIndex)
    {
        theProgress = playListModel->getPlayListScheduler()->getPlayListItemProgress(track, itemIndex);
    }
    else
    {
        theProgress = 0.0;
    }

    if (progress != theProgress)
    {
        progress = theProgress;
        repaint();
    }
}

void PlayListTableListBoxItem::update(int columnId, int rowNumber, bool isSelected)
{
    this->columnNumber = columnId;
    this->rowNumber = rowNumber;
    selected = isSelected;
    
    
    repaint();
}

std::shared_ptr<audium::PlayListItem> PlayListTableListBoxItem::getPlayListItem() const
{
    return playListModel->getAudioTrack()->getPlayListContainer()->getPlayListItem(getItemIndex());
}
