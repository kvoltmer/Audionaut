//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <JuceHeader.h>
#include "AudioTrackListBox.h"

#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Undo/UndoableContainerAction.h"
#include "Engine/PlayList/PlayListScheduler.h"

#include "Interface/Handlers/SnapToGridHandler.h"
#include "Interface/LookAndFeel/AudiumLookAndFeel.h"
#include "Interface/Handlers/ZoomHandler.h"
#include "Interface/Components/MiddlePanel/ArrangementView/PlayListItemComponent.h"
#include "Interface/Controls/DraggerControl.h"
#include "Interface/Controls/RegionLabel.h"
#include "Interface/Models/PlayListTableListBoxItem.h"

AudioTrackListBox::AudioTrackListBox (std::shared_ptr<audium::AudiumEngine> audiumEngine,
                                      std::shared_ptr<ZoomHandler> zoomHandler) :
    audium::ListBox("AudioTrackListBox", nullptr),
    audiumEngine(audiumEngine),
    zoomHandler(zoomHandler)
{
    setTitle (TRANS ("Arrangement"));

    // background is transparent
    setColour(ListBox::backgroundColourId, juce::Colours::transparentBlack);
}

AudioTrackListBox::~AudioTrackListBox()
{
}

void AudioTrackListBox::setNewGroupColour(std::shared_ptr<audium::AudioTrack> audioTrack)
{
    if (audioTrack->getViewState().getColour() == juce::Colours::pink)
    {
        audioTrack->getViewState().setColour(audiumEngine->getAudioTrackContainer()->getNewAudioTrackColour());
    }
}

void AudioTrackListBox::filesDropped (const juce::StringArray& filenames, double position, bool undo)
{
    if ( !filenames.isEmpty()) {
                
        zoomHandler->snapToGrid(position);
        
        std::function<void (std::string)> callback = [this](std::string error) {
            juce::NativeMessageBox::showMessageBoxAsync(MessageBoxIconType::WarningIcon,
                                                        "Failed to open File.",
                                                        "Failed to open: " + juce::String(error));
        };
        
        
        audiumEngine->getAudioTrackContainer()->addAudioFiles(filenames,
                                                              position,
                                                              callback,
                                                              undo);

    }
    externalDragAndDrop = false;
    repaint();
}

void AudioTrackListBox::filesDropped (const juce::StringArray& filenames, int mouseX, int mouseY)
{
    auto position = zoomHandler->xToClocksWithOffset(mouseX);
    filesDropped(filenames, position, true);
}

void AudioTrackListBox::fileDragEnter (const juce::StringArray& files, int x, int y)
{
    externalDragAndDrop = true;
    repaint();
}

void AudioTrackListBox::fileDragMove (const StringArray& files, int x, int y)
{
    auto start = zoomHandler->xToClocksWithOffset(x);
    auto end = start + 0.01;
    Range<double> rangeInClocks(start, end);
    
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackListBox::fileDragExit (const juce::StringArray& files)
{
    externalDragAndDrop = false;
    zoomHandler->getSnapToGridHandler()->clearRange();
    repaint();
}

bool AudioTrackListBox::isInterestedInDragSource (const SourceDetails &dragSourceDetails)
{
    if (dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;

    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get()) != nullptr)
        return true;
    
    if (dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get()) != nullptr) {
        return true;
    }

    return false;
}

void AudioTrackListBox::itemDragEnter (const SourceDetails &dragSourceDetails)
{
    if (dragSourceDetails.localPosition.y < AudiumLookAndFeel::transportPositionControlHeight)
        return;
    
    externalDragAndDrop = true;
    repaint();
}

void AudioTrackListBox::itemDragMove (const SourceDetails &dragSourceDetails)
{
    if (dragSourceDetails.localPosition.y < AudiumLookAndFeel::transportPositionControlHeight)
        return;
    
    auto x = dragSourceDetails.localPosition.x;
    auto length = 0.01;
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

    auto start = zoomHandler->xToClocksWithOffset(x);
    auto end = start + length;
    Range<double> rangeInClocks(start, end);
    
    zoomHandler->getSnapToGridHandler()->publishRange(rangeInClocks);
}

void AudioTrackListBox::itemDragExit (const SourceDetails &dragSourceDetails)
{
    externalDragAndDrop = false;
    zoomHandler->getSnapToGridHandler()->clearRange();
    repaint();
}

void AudioTrackListBox::itemDropped (const SourceDetails &dragSourceDetails)
{
    if (dragSourceDetails.localPosition.y < AudiumLookAndFeel::transportPositionControlHeight)
        return;
    
    // undo
    auto action = std::make_unique<audium::UndoableContainerAction>(*audiumEngine->getAudioTrackContainer());
    
    auto x = dragSourceDetails.localPosition.x;
    
    // apply x offset
    if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get()))
        x -= playListItemComponent->getDraggerControl()->mouseDownOffset.getX();
        
    auto pos = zoomHandler->xToClocksWithOffset(x);
    zoomHandler->snapToGrid(pos);
    
    bool success = false;
    
    if (dynamic_cast<RegionLabel*>(dragSourceDetails.sourceComponent.get()) != nullptr) {
        // no new, empty track when there is nothing to put on it
        if (! audiumEngine->getAudioTrackContainer()->getAudioRegionAdapter().getSelectedAudioRegions().empty()) {
            auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());
            setNewGroupColour(audioTrack);
            success = audioTrack->dropSelectedAudioRegions(pos, audium::clocks);
        }
    }
    else if (auto playListItemComponent = dynamic_cast<PlayListItemComponent*>(dragSourceDetails.sourceComponent.get())) {
        auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());
        setNewGroupColour(audioTrack);
        audioTrack->dropPlayListItem(playListItemComponent->getPlayListItem(), pos, audium::clocks);
        success = true;
    }
    else if (auto playListTableListBoxItem = dynamic_cast<PlayListTableListBoxItem*>(dragSourceDetails.sourceComponent.get())) {
        auto audioTrack = audiumEngine->getAudioTrackContainer()->createNewAudioTrack(juce::String());
        setNewGroupColour(audioTrack);
        audioTrack->dropPlayListItem(playListTableListBoxItem->getPlayListItem(), pos, audium::clocks);
        success = true;
    }
    else if (auto tree = dynamic_cast<juce::FileTreeComponent*>(dragSourceDetails.sourceComponent.get())) {
        StringArray filenames;
        for (auto i = 0; i < tree->getNumSelectedFiles(); i++) {
            filenames.add (tree->getSelectedFile(i).getFullPathName());
        }
        filesDropped(filenames, pos, false);
        success = true;
    }
    
    if (success) {
        action->storeNewState();
        auto undoManager = audiumEngine->getAudioTrackContainer()->getUndoManager();
        undoManager->perform(action.release(), "item dropped");
        undoManager->beginNewTransaction();
    }
    
    zoomHandler->getSnapToGridHandler()->clearRange();
    externalDragAndDrop = false;
    repaint();
}


void AudioTrackListBox::paint (juce::Graphics& g)
{
    if (externalDragAndDrop) {
        auto height = getHeaderComponent()->getHeight();
        for (auto r = 0; r < getModel()->getNumRows(); r++) {
            height += getModel()->getRowHeight(r);
        }
        g.setColour(findColour(audium::secondaryBackgroundColourId).brighter().withAlpha(0.5f));

        // TODO: missing vertical offset?
        g.fillRect(0, height, getWidth(), std::max(0, getHeight() - height));
    }

    
    audium::ListBox::paint(g);
}

