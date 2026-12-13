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

    /// The tracks a drop will add at the end of the list, each with the
    /// clips it gets, shown below the last track; none hides them. For a
    /// lane as well, whose drop makes further tracks.
    void showTracksToCome (std::vector<std::vector<PlayListDropGhost>> tracks);
    void hideTracksToCome();
    /// The drop is made: they stay until the list has the rows of the real ones.
    void keepTracksToComeUntilRowsChange();
        
    void paint (juce::Graphics& g) override;
    
private:
    std::shared_ptr<audium::AudiumEngine> audiumEngine;
    std::shared_ptr<ZoomHandler> zoomHandler;
    
    bool externalDragAndDrop = false;

    // A drop below the last track makes a new track, or several. While a
    // drag hovers there, they are shown where they will be: their channel
    // rows and the clips the drop puts into them. They are only drawn; the
    // project is as it was until the drop.
    class TracksToCome;
    std::unique_ptr<TracksToCome> tracksToCome;
    /// One track to come with these clips.
    void showTrackToCome (std::vector<PlayListDropGhost> clips);

    /// The files of a drag as the tracks the drop makes of them at this
    /// place, each with its clips; none when they are no audio.
    /// `onTracksEach`: a track for each file (DraggedAudioFiles::onTracksEach).
    std::vector<std::vector<PlayListDropGhost>> tracksOfFiles (const juce::StringArray& files, double startClocks, bool onTracksEach);
    /// The selected regions, in the order a drop puts them into a new track.
    std::vector<std::shared_ptr<audium::AudioRegion>> selectedRegions() const;
    /// The ruler at the top of the list takes no drop.
    bool isOverRuler (int y) const;
    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioTrackListBox)
};
