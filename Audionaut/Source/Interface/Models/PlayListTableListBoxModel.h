//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Undo/UndoableContainerAction.h"

#include "Interface/Controls/PlayListTableListBox.h"
#include "Interface/ColourIds.h"
#include "Interface/Models/PlayListTableListBoxItem.h"
#include "Interface/Models/PlayListRows.h"

class PlayListTableListBoxModel : public juce::TableListBoxModel {
    
public:
    PlayListTableListBoxModel(std::shared_ptr<PlayListTableListBox> listBox,
                              std::shared_ptr<audium::AudiumEngine> engine,
                              std::shared_ptr<audium::AudioTrack> track) :
        listBox(listBox),
        audiumEngine(engine),
        audioTrack(track)
    {
    }
    
    // The rows are the clips and the gaps between them (see PlayListRow),
    // read anew whenever the table asks how many there are.
    int getNumRows() override
    {
        rows = audium::buildPlayListRows (*audioTrack->getPlayListContainer());

        // a selected gap that is gone takes its selection with it
        std::erase_if (selectedGaps, [this] (int itemIndex) { return gapRowBefore (itemIndex) < 0; });

        return static_cast<int> (rows.size());
    }

    /** The row with this number; a row there is none of comes back as a gap of no clip. */
    audium::PlayListRow getRow (int rowNumber) const
    {
        if (rowNumber >= 0 && rowNumber < static_cast<int> (rows.size()))
            return rows[static_cast<size_t> (rowNumber)];
        return { -1, true, 0.0 };
    }

    /** True when the play list no longer has the rows the table shows (a gap's length is not shown). */
    bool rowsOutOfDate() const
    {
        const auto current = audium::buildPlayListRows (*audioTrack->getPlayListContainer());
        return ! std::equal (rows.begin(), rows.end(), current.begin(), current.end(),
                             [] (const audium::PlayListRow& a, const audium::PlayListRow& b)
                             {
                                 return a.itemIndex == b.itemIndex && a.isGap == b.isGap;
                             });
    }

    /**
     * The table rows to show selected: those of the selected clips, given
     * by their play list indices, and the selected gaps.
     *
     * A gap is no object of the project, so its selection lives here. It
     * goes with the list's own selection (selectedRowsChanged) and is
     * dropped when the clips' selection changed anywhere else: selecting
     * a clip on the timeline deselects a gap as it deselects other clips.
     */
    juce::SparseSet<int> rowsForSelection (const juce::SparseSet<int>& selectedItems)
    {
        if (selectedItems != lastSelectedItems)
        {
            selectedGaps.clear();
            lastSelectedItems = selectedItems;
        }

        auto result = rowsForItems (selectedItems);
        for (const auto itemIndex : selectedGaps)
        {
            const auto row = gapRowBefore (itemIndex);
            if (row >= 0)
                result.addRange ({ row, row + 1 });
        }
        return result;
    }

    /** The table rows of the clips with these play list indices. */
    juce::SparseSet<int> rowsForItems (const juce::SparseSet<int>& items) const
    {
        juce::SparseSet<int> result;
        for (auto i = 0; i < items.size(); ++i)
        {
            const auto row = audium::rowForItem (rows, items[i]);
            if (row >= 0)
                result.addRange ({ row, row + 1 });
        }
        return result;
    }

    void paintRowBackground (juce::Graphics& g,
                                     int rowNumber,
                                     int width, int height,
                                     bool rowIsSelected) override
    {
        if (rowIsSelected)
        {
            g.fillAll (listBox->findColour(audium::listBoxBackgroundColourId));
        }
    }

    void paintCell (juce::Graphics& g,
                            int rowNumber,
                            int columnId,
                            int width, int height,
                            bool rowIsSelected) override
    {
    }

    juce::Component* refreshComponentForCell (int rowNumber, int columnId, bool isRowSelected,
                                                juce::Component* existingComponentToUpdate) override
    {
        if (existingComponentToUpdate == nullptr) {
            return new PlayListTableListBoxItem(this, columnId, rowNumber);
            
        }
        else {
            auto component = dynamic_cast<PlayListTableListBoxItem*>(existingComponentToUpdate);
            if (component != nullptr) {
                component->update(columnId, rowNumber, isRowSelected);
                return component;
            }
        }
        
        return nullptr;
    }

    // Delete removes the selected clips and closes the selected gaps: the
    // clips behind a gap move left by its length. Both are one undo step.
    void deleteKeyPressed (int lastRowSelected) override
    {
        auto& container = *audiumEngine->getAudioTrackContainer();
        if (selectedGaps.empty())
        {
            container.deleteSelectedObjects();
            return;
        }

        // from the last gap to the first, so the indices of those still to
        // close are not touched
        auto gaps = selectedGaps;
        selectedGaps.clear();
        std::sort (gaps.begin(), gaps.end(), std::greater<int>());

        auto action = std::make_unique<audium::UndoableContainerAction> (container, false);
        auto closed = false;
        for (const auto itemIndex : gaps)
            closed = audioTrack->getPlayListContainer()->closeGapBefore (itemIndex) || closed;

        const auto clipsSelected = ! container.getSelectionManager()->getSelectedObjects().empty();
        auto undoManager = container.getUndoManager();
        if (closed)
        {
            action->storeNewState();
            undoManager->perform (action.release(), "Close Gap");
            // deleting the clips below joins this transaction and ends it
            if (! clipsSelected)
                undoManager->beginNewTransaction();
        }

        if (clipsSelected)
            container.deleteSelectedObjects();
    }
    
    juce::var getDragSourceDescription (const juce::SparseSet< int > &rowsToDescribe) override
    {
        return "PlayListTableListBoxModel";
    }
    
    void selectedRowsChanged (int lastRowSelected) override
    {
        // The table drops selected rows itself when a refresh leaves it
        // fewer rows (a gap row gone while a clip is dragged): those row
        // numbers are of the rows before, and reading a selection from
        // them would deselect the clip under the mouse. The component sets
        // the selection anew after its refresh.
        if (refreshingRows)
            return;

        // the clips' selection goes to the project, the gaps' stays here
        // (see rowsForSelection)
        auto selectedRows = listBox->getSelectedRows();
        juce::SparseSet<int> selectedItems;
        selectedGaps.clear();
        for (auto i = 0; i < selectedRows.size(); ++i)
        {
            const auto row = getRow (selectedRows[i]);
            if (row.itemIndex < 0)
                continue;

            if (row.isGap)
                selectedGaps.push_back (row.itemIndex);
            else
                selectedItems.addRange ({ row.itemIndex, row.itemIndex + 1 });
        }

        audioTrack->getPlayListContainer()->playListItems.setSelectedRows(selectedItems);
        lastSelectedItems = selectedItems;
    }
    
    void backgroundClicked (const juce::MouseEvent&) override
    {
        listBox->deselectAllRows();
        audioTrack->getPlayListContainer()->playListItems.selectAllObjects(false);
        audioTrack->getAudioTrackContainer().sendActionMessage(audium::updateAll);
    }

    
    std::shared_ptr<PlayListTableListBox> listBox;

    /// Set by the component while it refreshes the table's rows; see selectedRowsChanged().
    bool refreshingRows = false;
    
    std::shared_ptr<audium::AudiumEngine> getAudiumEngine() const { return audiumEngine; }
    std::shared_ptr<audium::PlayListContainer> getPlayListContainer() const { return audioTrack->getPlayListContainer(); }
    std::shared_ptr<audium::PlayListScheduler> getPlayListScheduler() const { return audiumEngine->getPlayListScheduler(); }
    
    void setAudioTrack(std::shared_ptr<audium::AudioTrack> audioTrack_) { audioTrack = audioTrack_; }
    std::shared_ptr<audium::AudioTrack> getAudioTrack() const { return audioTrack; }
    
private:
    
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<audium::AudioTrack> audioTrack;
    /** The row of the gap in front of the clip with this play list index, or -1. */
    int gapRowBefore (int itemIndex) const
    {
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].isGap && rows[i].itemIndex == itemIndex)
                return static_cast<int> (i);
        return -1;
    }

    std::vector<audium::PlayListRow> rows;
    std::vector<int> selectedGaps;            // by the play list index of the clip behind each
    juce::SparseSet<int> lastSelectedItems;   // the clips' selection as this list last saw it
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListTableListBoxModel)
};
