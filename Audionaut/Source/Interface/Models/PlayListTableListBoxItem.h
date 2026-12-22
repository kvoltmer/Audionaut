//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Interface/Controls/ClipContextMenu.h"
#include "Engine/PlayList/PlayListLayout.h"

class PlayListTableListBoxModel;

class PlayListTableListBoxItem : public juce::Component, public juce::DragAndDropTarget, private juce::Timer
{
public:
    
    PlayListTableListBoxItem(PlayListTableListBoxModel* owner, int columnNumber, int rowNumber) :
        rowNumber(rowNumber),
        playListModel(owner),
        columnNumber(columnNumber)
    {
        startTimer(25);
    }
    
    ~PlayListTableListBoxItem()
    {
        stopTimer();
    }
    
    void paint(juce::Graphics& g) override;

    /// The row's own component is what the mouse lands on: it says what the row shows, as the table does for the row.
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;
    
    void mouseDrag(const juce::MouseEvent& e) override;
    
    void mouseDown (const juce::MouseEvent& e) override;
    void mouseUp (const juce::MouseEvent& e) override;
    
    void mouseDoubleClick (const juce::MouseEvent&) override;
    
    bool isInterestedInDragSource (const juce::DragAndDropTarget::SourceDetails &dragSourceDetails) override;
    
    void updateInsertLines(const juce::DragAndDropTarget::SourceDetails &dragSourceDetails);
    
    void hideInsertLines()
    {
        insertBefore = false;
        insertAfter = false;
        dropOnGap = false;
        
        repaint();
    }
    void itemDragEnter (const SourceDetails &dragSourceDetails) override
    {
        updateInsertLines(dragSourceDetails);
    }
    
    void itemDragMove (const SourceDetails &dragSourceDetails) override
    {
        updateInsertLines(dragSourceDetails);
    }
    
    void itemDragExit (const SourceDetails &dragSourceDetails) override
    {
        hideInsertLines();
        clearDropPreview();
    }
    
    void itemDropped (const SourceDetails &dragSourceDetails) override;
    
    bool shouldDrawDragImageWhenOver () override
    {
        return true;
    }
    
    void timerCallback() override;
    
    void update(int columnId, int rowNumber, bool isSelected);
    
    /// The circle at the right of the row, filled as a pie by how far the
    /// transport is through the row's clip or gap; nothing while the
    /// transport is outside of it.
    void drawPlayPosition (juce::Graphics& g, juce::Colour colour);

    /// How much of the row the circle leaves for the text.
    int getTextWidth() const;
    
    int rowNumber = 0;
    
    const PlayListTableListBoxModel* getPlayListModel() const { return playListModel; }
    
    std::shared_ptr<audium::PlayListItem> getPlayListItem() const;

    /** True when this row shows a gap between clips rather than a clip. */
    bool isGapRow() const;

    /** The play list index of the clip this row shows, -1 for a gap row. */
    int getItemIndex() const;
    
private:
    
    bool insertAfter = false;
    void paintGap (juce::Graphics& g);

    /// Selects by a click on this row as the modifier keys say, through
    /// the table; isMouseUp as for ListBox::selectRowsBasedOnModifierKeys.
    void selectByClick (const juce::ModifierKeys& mods, bool isMouseUp);

    /// What a drop of this drag at this point of the row is: the lines
    /// drawn, the arrangement's preview and the drop itself all go by it.
    struct Drop
    {
        enum class Kind { none, moveItem, insertRegions };
        Kind kind = Kind::none;
        int sourceIndex = -1;   // moveItem: the play list index of the dragged clip
        audium::PlayListPlace place = audium::PlayListPlace::beforeItem;
        int itemIndex = -1;     // the item the place is relative to

        bool operator== (const Drop&) const = default;
    };
    Drop dropFor (const SourceDetails& dragSourceDetails) const;

    // the arrangement's preview of the drop (PlayListDropPreview)
    void showDropPreview (const Drop& drop);
    /// The drop the preview was last asked for by this row: a drag asks
    /// for the same with every move of the mouse.
    std::optional<Drop> previewedDrop;
    void clearDropPreview();
    void finishDropPreview();

    bool insertBefore = false;
    bool dropOnGap = false;   // a drag hovers over this gap row
    PlayListTableListBoxModel* playListModel;
    
    int columnNumber = 0;
    
    bool selected = false;

    /// The row's text as it was last shortened to fit, and what it was shortened from.
    struct ShownText
    {
        juce::String fullText;
        int width = -1;
        juce::String text;
    };
    ShownText shownText;

    /// How far the transport is through the row's clip or gap, 0 to 1;
    /// none while it is outside of it.
    std::optional<double> progress;
    std::optional<double> progressAtTransport() const;
    
    ClipContextMenu contextMenu;

};
