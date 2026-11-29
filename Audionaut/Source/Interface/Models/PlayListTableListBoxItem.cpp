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

void PlayListTableListBoxItem::updateInsertLines(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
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
    
    // The rows read as a sequence of clips and gaps, and a drop goes where
    // it is made: in front of or behind a clip row's clip - a gap next to
    // it keeps its width - or into a gap row's gap (see PlayListPlace).
    const auto row = playListModel->getRow(rowNumber);
    const auto before = dragSourceDetails.localPosition.y < getHeight() / 2;
    const auto place = row.isGap ? audium::PlayListPlace::intoGapBeforeItem
                     : before    ? audium::PlayListPlace::beforeItem
                                 : audium::PlayListPlace::afterItem;
    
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

void PlayListTableListBoxItem::drawPlayCursor (juce::Graphics& g)
{
    // The play position is a cursor that travels across the row: a thin
    // line with a triangle on top, as in the arrangement. A filled bar
    // would read as the row's selection.
    if (columnNumber != 1 || ! playing || progress < 0.0 || progress > 1.0)
        return;

    const auto lineWidth = 1.5f;
    const auto head = 7.0f;   // width of the triangle, its height is half of it
    const auto bounds = getLocalBounds().toFloat();
    const auto x = juce::jlimit (lineWidth * 0.5f,
                                 bounds.getWidth() - lineWidth * 0.5f,
                                 bounds.getWidth() * (float) progress);

    g.setColour (juce::Colours::white.withAlpha (0.85f));
    g.fillRect (x - lineWidth * 0.5f, 0.0f, lineWidth, bounds.getHeight());

    juce::Path triangle;
    triangle.addTriangle (x - head * 0.5f, 0.0f,
                          x + head * 0.5f, 0.0f,
                          x,               head * 0.5f);
    g.fillPath (triangle);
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

    // on top of the name, so the cursor stays visible while it crosses it
    drawPlayCursor(g);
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
            track->getAudioTrackContainer().getSelectionManager()->deselectAll();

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
    const auto isPlaying = itemIndex >= 0 && itemPlaying == itemIndex;
    const auto theProgress = isPlaying
        ? playListModel->getPlayListScheduler()->getPlayListItemProgress(track, itemIndex)
        : 0.0;

    if (progress != theProgress || playing != isPlaying)
    {
        progress = theProgress;
        playing = isPlaying;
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
