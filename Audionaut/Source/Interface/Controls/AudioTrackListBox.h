//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>
#include "Interface/Widgets/audium_ListBox.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Group/AudioTrack.h"

class ZoomHandler;
class DraggedAudioFiles;
struct PlayListDropGhost;

class AudioTrackListBox  : public audium::ListBox, public juce::FileDragAndDropTarget, public juce::DragAndDropTarget
{
public:
    AudioTrackListBox (std::shared_ptr<audium::AudiumEngine> audiumEngine,
                       std::shared_ptr<ZoomHandler> zoomHandler);
    ~AudioTrackListBox() override;
    
    void filesDropped (const juce::StringArray& filenames, double pos, bool undo);
    
    /// FileDragAndDropTarget overrides
    void filesDropped (const juce::StringArray& filenames, int mouseX, int mouseY) override;
    bool isInterestedInFileDrag (const juce::StringArray& /*files*/) override { return true; }
    void fileDragEnter (const juce::StringArray& files, int x, int y) override;
    void fileDragMove (const StringArray& files, int x, int y) override;
    void fileDragExit (const juce::StringArray& files) override;
    
    /// DragAndDropTarget overrides
    bool isInterestedInDragSource (const SourceDetails &dragSourceDetails) override;
    void itemDragEnter (const SourceDetails &dragSourceDetails) override;
    void itemDragMove (const SourceDetails &dragSourceDetails) override;
    void itemDragExit (const SourceDetails &dragSourceDetails) override;
    void itemDropped (const SourceDetails &dragSourceDetails) override;
    bool shouldDrawDragImageWhenOver () override { return true; }
    
    void setNewGroupColour(std::shared_ptr<audium::AudioTrack> track);
        
    void paint (juce::Graphics& g) override;
    
private:
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<ZoomHandler> zoomHandler;
    
    bool externalDragAndDrop = false;

    // A drop below the last track makes a new track. While a drag hovers
    // there, that track is shown where it will be: its channel rows and
    // the clips the drop puts into it. It is only drawn; the project is
    // as it was until the drop.
    class TrackToCome;
    std::unique_ptr<TrackToCome> trackToCome;
    void showTrackToCome (std::vector<PlayListDropGhost> clips);
    void hideTrackToCome();

    /// The files of a drag as the clip the drop makes of them at this place; none when they are no audio.
    std::vector<PlayListDropGhost> clipsOfFiles (const juce::StringArray& files, double startClocks);
    /// The selected regions, in the order a drop puts them into a new track.
    std::vector<std::shared_ptr<audium::AudioRegion>> selectedRegions() const;
    DraggedAudioFiles* getDraggedFiles();
    /// The ruler at the top of the list takes no drop.
    bool isOverRuler (int y) const;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioTrackListBox)
};
