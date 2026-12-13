//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.


#pragma once

#include <JuceHeader.h>
#include "Engine/AudiumEngine.h"
#include "Engine/ActionMessages.h"
#include "Engine/Group/AudioTrack.h"

#include "Interface/Models/PlayListTableListBoxModel.h"
#include "Interface/Controls/PlayListTableListBox.h"
#include "Interface/Models/RowNames.h"
#include "Interface/Accessibility/AccessibleControls.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"

class PlayListComponent  : public juce::Component, public juce::DragAndDropTarget, public juce::AsyncUpdater
{
public:
    PlayListComponent(std::shared_ptr<audium::AudiumEngine> audiumEngine, std::shared_ptr<audium::AudioTrack> track) :
        audiumEngine(audiumEngine),
        audioTrack(track)
    {
        playListTableListBox.reset(new PlayListTableListBox(this));

        playListTableListBox->setMultipleSelectionEnabled(true);
        addAndMakeVisible(playListTableListBox.get());
        
        playListTableListBox->getHeader().addColumn ("", 1, 250, 0, 800,
                                                     juce::TableHeaderComponent::notResizableOrSortable);
        playListTableListBox->getHeader().setStretchToFitActive (true);
        
        playListTableListBox->setHeaderHeight(0);   // the table's header only lays out the column; the Header below shows the track
        playListTableListBox->setOutlineThickness (0);
        playListTableListBox->setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        
        playListTableListBoxModel = std::make_unique<PlayListTableListBoxModel> (playListTableListBox, audiumEngine, track);
        playListTableListBox->setModel(playListTableListBoxModel.get());
        playListTableListBox->nameForRow = [this] (int rowNumber) -> juce::String {
            if (playListTableListBoxModel == nullptr || rowNumber < 0 || rowNumber >= playListTableListBoxModel->getNumRows())
                return {};
            return audium::rowNames::forPlayListRow (*playListTableListBoxModel->getPlayListContainer(),
                                                     playListTableListBoxModel->getRow (rowNumber));
        };

        header = std::make_unique<Header> (*this);
        addAndMakeVisible (header.get());

        updateUI(track);
    }

    ~PlayListComponent() override
    {
        playListTableListBox->setModel(nullptr);
        playListTableListBox = nullptr;
        playListTableListBoxModel = nullptr;
    }

    void paint (juce::Graphics& g) override;

    void resized() override
    {
        auto bounds = getLocalBounds();
        header->setBounds (bounds.removeFromTop (AudiumLookAndFeel::tableHeaderHeight));
        playListTableListBox->setBounds (bounds);
    }
    
    void handleAsyncUpdate() override
    {
        refreshRows();
    }
    
    void updateInsertLines(const SourceDetails &dragSourceDetails);

    bool isInterestedInDragSource (const juce::DragAndDropTarget::SourceDetails &dragSourceDetails) override;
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
        itemDrag = false;
        clearDropPreview();
        repaint();
    }
    
    void itemDropped (const SourceDetails &dragSourceDetails) override;
    
    bool shouldDrawDragImageWhenOver () override
    {
        return true;
    }
    
    void updateSelection()
    {
        // the selected clips' rows - gap rows sit between them (see
        // PlayListRow) - and the gaps selected in this list
        const auto selectedItems = audioTrack->getPlayListContainer()->playListItems.getSelectedRows();
        playListTableListBox->setSelectedRows(playListTableListBoxModel->rowsForSelection(selectedItems),
                                              juce::dontSendNotification);

        header->repaint();   // the selection tint
    }
    
    void updateUI(std::shared_ptr<audium::AudioTrack> audioTrack_)
    {
        audioTrack = audioTrack_;
        playListTableListBox->setTitle (TRANS ("Playlist") + ", " + audioTrack->getAudioTrackName());
        playListTableListBoxModel->setAudioTrack(audioTrack_);
        
        refreshRows();
    }

    /**
     * Brings the rows in line with the play list after a clip moved on the
     * timeline: a gap may have opened, closed or changed its length, and
     * the order may have changed. Cheap when nothing did, so it can follow
     * every step of a drag.
     */
    void updateRows()
    {
        if (playListTableListBoxModel->rowsOutOfDate())
            refreshRows();
    }
    
    std::shared_ptr<audium::AudioTrack> getAudioTrack() const { return audioTrack; }

    /** Deselects this list's gaps: a gap was selected in another list (see PlayListContainerComponent). */
    void clearGapSelection()
    {
        if (playListTableListBoxModel->clearSelectedGaps())
            updateSelection();
    }

private:
    /**
     * Reads the rows anew and sets the selection on them. The rows come
     * first, as the selection is set by row number; what the table makes
     * of its old selection while the rows change is not a selection
     * anyone made (see PlayListTableListBoxModel::selectedRowsChanged).
     */
    void refreshRows()
    {
        {
            const juce::ScopedValueSetter<bool> refreshing (playListTableListBoxModel->refreshingRows, true);
            playListTableListBoxModel->refreshRows();
            playListTableListBox->updateContent();
        }
        updateSelection();
        playListTableListBox->repaint();
    }

    /**
     * The track's name over its playlist, drawn as the track's header in the
     * arrangement and the band over its mixer strips: the name in the
     * track's colour on the plain background, a tint of that colour while
     * the track is selected. A click selects the track as those do: plain
     * replaces the selection, Cmd adds or removes the track.
     */
    class Header : public juce::Component
    {
    public:
        explicit Header (PlayListComponent& owner_) : owner (owner_) {}

        void paint (juce::Graphics& g) override
        {
            auto& track = *owner.audioTrack;
            const auto colour = track.getViewState().getColour();
            if (track.isSelected())
                g.fillAll (colour.withAlpha (0.25f));
            g.setColour (juce::Colours::black);
            g.drawRect (getLocalBounds(), 1);
            g.setColour (colour);
            g.setFont (AudiumLookAndFeel::getTableHeaderFontOptions());   // as the region list's header under it
            AudiumLookAndFeel::drawTextWithMiddleEllipsis (g, track.getAudioTrackName() + " - Playlist", getLocalBounds().reduced (4, 0), juce::Justification::centredLeft);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (! e.mods.isPopupMenu())
                select (e.mods);
        }

        std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
        {
            return audium::accessibleControls::makeButton (*this, {
                [this] { return audium::rowNames::forTrack (*owner.audioTrack) + ", " + TRANS ("playlist"); },
                [this] { select ({}); },
                {},
                [] { return TRANS ("Selects the track"); },
                [this] { return owner.audioTrack->isSelected(); } });
        }

        void select (const juce::ModifierKeys& mods)
        {
            auto& track = *owner.audioTrack;
            if (! mods.isAnyModifierKeyDown() && ! track.isSelected())
                track.getSelectionManager()->deselectAll();
            track.setSelected (mods.isCommandDown() ? ! track.isSelected() : true);
            track.getAudioTrackContainer().sendActionMessage (audium::updateAll);
        }

    private:
        PlayListComponent& owner;
    };

    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<audium::AudioTrack> audioTrack;
    std::unique_ptr<Header> header;
    std::shared_ptr<PlayListTableListBox> playListTableListBox;
    std::unique_ptr<PlayListTableListBoxModel> playListTableListBoxModel;
    
    bool itemDrag = false;

    // the arrangement's preview of a drop behind the last row (PlayListDropPreview)
    bool isBelowRows (const SourceDetails& dragSourceDetails) const;
    int rowsBottom() const;          // the y where the rows end
    // the preview asked for by this drag, and of what, to ask again only for another
    bool dropPreviewShown = false;
    std::vector<std::shared_ptr<audium::AudioRegion>> previewedRegions;
    std::vector<const audium::PlayListItem*> previewedClips;
    void forgetDropPreview();
    void showDropPreview();
    void clearDropPreview();
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlayListComponent)
};
