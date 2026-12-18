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
#include "Interface/Accessibility/AccessibleControls.h"
#include "Interface/Models/RowNames.h"

using namespace juce;

std::unique_ptr<juce::AccessibilityHandler> PlayListTableListBoxItem::createAccessibilityHandler()
{
    return audium::accessibleControls::makeText (*this, [this]
    {
        return audium::rowNames::forPlayListRow (*playListModel->getAudioTrack()->getPlayListContainer(),
                                                 playListModel->getRow (rowNumber));
    });
}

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

PlayListTableListBoxItem::Drop PlayListTableListBoxItem::dropFor(const SourceDetails& dragSourceDetails) const
{
    Drop drop;

    // The rows read as a sequence of clips and gaps, and a drop goes where
    // it is made: in front of or behind a clip row's clip - a gap next to
    // it keeps its width - or into a gap row's gap (see PlayListPlace).
    const auto row = playListModel->getRow(rowNumber);
    drop.itemIndex = row.itemIndex;
    drop.place = row.isGap ? audium::PlayListPlace::intoGapBeforeItem
               : dragSourceDetails.localPosition.y < getHeight() / 2 ? audium::PlayListPlace::beforeItem
                                                                     : audium::PlayListPlace::afterItem;

    if (row.itemIndex < 0)
    {
        // a row the play list has no clip for (any more): nothing to drop on
    }
    else if (auto item = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()))
    {
        drop.sourceIndex = item->getItemIndex();
        if (drop.sourceIndex >= 0)
            drop.kind = Drop::Kind::moveItem;
    }
    else if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
    {
        drop.kind = Drop::Kind::insertRegions;
    }

    return drop;
}

void PlayListTableListBoxItem::showDropPreview(const Drop& drop)
{
    auto* host = findParentComponentOfClass<PlayListDropPreviewHost>();
    if (host == nullptr)
        return;

    auto& preview = host->getPlayListDropPreview();
    const auto track = playListModel->getAudioTrack();

    switch (drop.kind)
    {
        case Drop::Kind::moveItem:
            preview.showMove(track, drop.sourceIndex, drop.place, drop.itemIndex);
            break;
        case Drop::Kind::insertRegions:
            preview.showInsert(track, track->getSelectedAudioRegions(), drop.place, drop.itemIndex);
            break;
        case Drop::Kind::none:
            preview.clear();
            break;
    }
}

void PlayListTableListBoxItem::clearDropPreview()
{
    previewedDrop.reset();
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().clear();
}

void PlayListTableListBoxItem::finishDropPreview()
{
    previewedDrop.reset();
    if (auto* host = findParentComponentOfClass<PlayListDropPreviewHost>())
        host->getPlayListDropPreview().finish();
}

void PlayListTableListBoxItem::updateInsertLines(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails)
{
    const auto drop = dropFor(dragSourceDetails);

    // the preview is worked out anew only for another drop
    if (previewedDrop != drop)
    {
        showDropPreview(drop);
        previewedDrop = drop;
    }

    const auto ontoGap = (drop.place == audium::PlayListPlace::intoGapBeforeItem);

    // a clip dragged over its own row is where it is
    if (! ontoGap && drop.kind == Drop::Kind::moveItem && drop.sourceIndex == drop.itemIndex)
    {
        repaint();
        return;
    }

    // a drop anywhere on a gap goes into the gap, so the whole row is the
    // target; the lines of the clip rows around it keep the gap
    dropOnGap = ontoGap;
    insertBefore = (drop.place == audium::PlayListPlace::beforeItem);
    insertAfter = (drop.place == audium::PlayListPlace::afterItem);
    
    repaint();
}

void PlayListTableListBoxItem::itemDropped (const SourceDetails &dragSourceDetails)
{
    auto playListContainer = playListModel->getPlayListContainer();
    
    
    // Undo: store old state
    auto action = std::make_unique<audium::UndoableContainerAction>(playListModel->getAudioTrack()->getAudioTrackContainer());
    
    const auto drop = dropFor(dragSourceDetails);

    // the clips are shown where the drop puts them until the arrangement
    // has laid them out there
    finishDropPreview();
    
    bool modified = false;
    
    switch (drop.kind)
    {
        case Drop::Kind::moveItem:
            modified = playListContainer->movePlayListItem(drop.sourceIndex, drop.place, drop.itemIndex);
            break;
        case Drop::Kind::insertRegions:
            playListModel->getAudioTrack()->dropSelectedAudioRegions(drop.place, drop.itemIndex);
            modified = true;
            break;
        case Drop::Kind::none:
            break;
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

namespace
{
    constexpr int playPositionDiameter = 10;
    constexpr int playPositionMargin = 6;
}

int PlayListTableListBoxItem::getTextWidth() const
{
    // always, so the text does not move when the circle comes and goes
    return std::max (0, getWidth() - 6 - playPositionDiameter - playPositionMargin);
}

void PlayListTableListBoxItem::drawPlayPosition (juce::Graphics& g, juce::Colour colour)
{
    if (! progress.has_value())
        return;

    const auto diameter = static_cast<float> (playPositionDiameter);
    const juce::Rectangle<float> circle (static_cast<float> (getWidth() - playPositionMargin) - diameter,
                                         (static_cast<float> (getHeight()) - diameter) * 0.5f,
                                         diameter, diameter);

    // the played part as a pie from twelve o'clock, clockwise
    juce::Path pie;
    pie.addPieSegment (circle, 0.0f, juce::MathConstants<float>::twoPi * static_cast<float> (*progress), 0.0f);
    g.setColour (colour);
    g.fillPath (pie);

    g.setColour (colour.withMultipliedAlpha (0.6f));
    g.drawEllipse (circle.reduced (0.5f), 1.0f);
}

void PlayListTableListBoxItem::paintGap(juce::Graphics& g)
{
    // a gap is an empty row; the table paints its selection behind it.
    // Only a drag hovering over it shows: the whole row takes the drop.
    const auto trackColour = playListModel->getAudioTrack()->getViewState().getColour();

    if (dropOnGap)
    {
        g.setColour(trackColour);
        g.drawRect(getLocalBounds(), 2);
    }

    drawPlayPosition(g, trackColour);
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

        // shortening measures the text several times over, so it is done once per text and width and kept:
        // the row is painted with every step of its play position
        const auto textWidth = getTextWidth();
        if (shownText.fullText != text || shownText.width != textWidth)
        {
            shownText.fullText = text;
            shownText.width = textWidth;
            shownText.text = AudiumLookAndFeel::withMiddleEllipsis (text, g.getCurrentFont(), (float) textWidth);
        }

        g.drawText (shownText.text, juce::Rectangle<int> { 4, 0, textWidth, getHeight() }, juce::Justification::centredLeft, false);

        drawPlayPosition (g, selected ? groupHighlightColour : groupColour);
        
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

void PlayListTableListBoxItem::selectByClick (const juce::ModifierKeys& mods, bool isMouseUp)
{
    // The table works the selection out from the modifier keys - plain,
    // Cmd to add or remove a row, Shift for a range - and tells the model,
    // which hands the clips' part of it to the project and keeps the gaps'
    // (selectedRowsChanged). Asked directly: the row component the cells
    // sit in decides by what it last drew, and leaves a selected row to a
    // mouse up that the cells do not pass on.
    auto& table = *playListModel->listBox;
    table.selectRowsBasedOnModifierKeys (rowNumber, mods, isMouseUp);

    // a click that leaves the rows as they are still has the model take
    // note of what was deselected in the project around it
    playListModel->selectedRowsChanged (rowNumber);
}

void PlayListTableListBoxItem::mouseDown (const juce::MouseEvent& e)
{
    auto track = playListModel->getAudioTrack();

    // a gap has no clip to select in the project, export or drag. Its row
    // is selected in the table, so the gap can be deleted.
    if (isGapRow())
    {
        if (e.mods.isPopupMenu())
            return;

        if (! e.mods.isAnyModifierKeyDown())
        {
            // a plain click selects this gap alone: no clips, and no gaps
            // of the other tracks' lists
            track->getAudioTrackContainer().getSelectionManager()->deselectAll();
            if (auto* lists = findParentComponentOfClass<PlayListContainerComponent>())
                lists->clearGapSelectionsExcept (playListModel->listBox->owner);
        }

        // at once, also where it is one of several selected rows: there is
        // no drag of a gap to keep them for
        selectByClick (e.mods, true);
        track->getAudioTrackContainer().sendActionMessage(audium::updateSelection);
        return;
    }

    if (e.mods.isPopupMenu())
        contextMenu.show (*this, getPlayListModel()->getAudiumEngine(), [this] { return getPlayListItem(); });

    auto container = track->getPlayListContainer();

    if (auto item = container->getPlayListItem(getItemIndex())) {

        if (!e.mods.isAnyModifierKeyDown() && !item->isSelected()) {
            track->getAudioTrackContainer().getSelectionManager()->deselectAll();
        }
        else {
            // a selection is of one track's clips
            auto objects = track->getAudioTrackContainer().getSelectionManager()->getSelectedObjects();
            for (auto object : objects) {
                if (auto other = dynamic_cast<audium::PlayListItem*>(object.get())) {
                    if (other->getRegion()->getAudioTrack() != track)
                        object->setSelected(false);
                }
            }
        }
    }

    // A plain click on one of several selected clips leaves them selected
    // for now: they may be about to be dragged. See mouseUp().
    selectByClick (e.mods, false);

    // update
    track->getAudioTrackContainer().sendActionMessage(audium::updateSelection);
}

void PlayListTableListBoxItem::mouseUp (const juce::MouseEvent& e)
{
    // a plain click on one of several selected clips, and no drag: that
    // clip alone is selected
    if (isGapRow()
        || e.mods.isAnyModifierKeyDown()
        || e.mods.isPopupMenu()
        || e.mouseWasDraggedSinceMouseDown())
        return;

    auto& table = *playListModel->listBox;
    if (table.getNumSelectedRows() > 1 && table.isRowSelected (rowNumber))
    {
        selectByClick (e.mods, true);
        playListModel->getAudioTrack()->getAudioTrackContainer().sendActionMessage(audium::updateSelection);
    }
}

void PlayListTableListBoxItem::mouseDoubleClick (const juce::MouseEvent&)
{
    if (isGapRow())
        return;

    auto track = playListModel->getAudioTrack();
    playListModel->getPlayListScheduler()->setCurrentPositionAtPlayListItemIndex(track, getItemIndex());
}

std::optional<double> PlayListTableListBoxItem::progressAtTransport() const
{
    const auto row = playListModel->getRow(rowNumber);
    const auto container = playListModel->getAudioTrack()->getPlayListContainer();
    const auto item = container->getPlayListItem(row.itemIndex);
    if (item == nullptr)
        return {};

    const auto context = audium::clocks;
    const auto scheduler = playListModel->getPlayListScheduler();
    const auto position = scheduler->getAbsolutePosition(context);

    if (row.isGap)
    {
        // from where everything in front has ended to the clip behind
        const juce::Range<double> gap (container->getFurthestEndBefore(row.itemIndex, context),
                                       item->getAbsolutePosition(context));
        if (gap.isEmpty() || ! gap.contains(position))
            return {};

        return (position - gap.getStart()) / gap.getLength();
    }

    // a clip being recorded has no length to be some way through
    if (item->isRecording() || ! item->getAbsolutePositionRange(context).contains(position))
        return {};

    return scheduler->getPlayListItemProgress(playListModel->getAudioTrack(), row.itemIndex);
}

void PlayListTableListBoxItem::timerCallback()
{
    const auto theProgress = progressAtTransport();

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
