//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <map>

#include <JuceHeader.h>
#include "Engine/Streamable.h"
#include "Engine/TimeContext.h"
#include "Engine/Analysis/AnalysisCache.h"
#include "Engine/Group/AudioTrackViewState.h"
#include "Engine/Core/DspClipData.h"
#include "Engine/Core/AudioClipContainer.h"
#include "Engine/Selection/Selectable.h"
#include "Engine/Selection/SelectionManager.h"
#include "Engine/Selection/SelectableObjectContainer.h"
#include "Engine/Undo/UndoableContainerAction.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/Effects/InsertChain.h"

namespace audium {

class AudioResourceContainer;
class AudioResource;
class PlayListItem;
class PlayListScheduler;
class VoiceSourceContainer;
class ResourceGroup;
class AudioChannel;
class PositionableBase;
class AudioTrackContainer;
class AudioChannelData;
class AnalysisProvider;

typedef SelectableObjectContainer<ResourceGroup> tResourceGroupContainer;
typedef SelectableObjectContainer<AudioChannel> tAudioChannelContainer;

struct UndoableChannelAction;

/**
 * @class AudioTrack
 * @brief Represents an audio track in the application.
 *
 * The `AudioTrack` class provides functionality for managing audio resources, channels,
 * playlists, and other track-related operations. It supports undoable actions, selection,
 * and serialization.
 */
class AudioTrack : public Streamable, public Selectable
{
    
public:
    /**
     * @brief Constructs an `AudioTrack` instance.
     * @param owner_ Reference to the owning `AudioTrackContainer`.
     * @param audioResourceContainer_ Reference to the container holding audio resources.
     * @param voiceSourceContainer_ Shared pointer to the voice source container.
     * @param selectionManager_ Shared pointer to the selection manager.
     * @param resourceGroups_ Shared pointer to the resource group container.
     * @param channels_ Shared pointer to the audio channel container.
     * @param nameString_ The name of the audio track.
     */
    AudioTrack(AudioTrackContainer &owner_,
               AudioResourceContainer &audioResourceContainer_,
               std::shared_ptr<VoiceSourceContainer> voiceSourceContainer_,
               std::shared_ptr<SelectionManager> selectionManager_,
               std::shared_ptr<tResourceGroupContainer> resourceGroups_,
               std::shared_ptr<tAudioChannelContainer> channels_,
               std::shared_ptr<AnalysisProvider> analysisProvider_,
               juce::String nameString_);
    
    /**
     * @brief Destructor for `AudioTrack`.
     */
    virtual ~AudioTrack() override;
    
    /**
     * @brief Cleans up resources associated with the audio track.
     */
    void cleanup() override;
    
    /**
     * @brief Gets the name of the audio track.
     * @return The name of the audio track.
     */
    const juce::String getAudioTrackName() const { return name; }
    
    /**
     * @brief Sets the name of the audio track.
     * @param newName The new name for the audio track.
     */
    void setAudioTrackName(const juce::String newName);
    
    /**
     * @brief Gets the index of the audio track within its container.
     * @return The index of the track.
     */
    const int getId() const;
    
    /**
     * @brief Gets the channel offset of the audio track.
     * @return The channel offset.
     */
    const int getChannelOffset() const;
    
    // pointer and references to other classes:
    AudioResourceContainer &getAudioResourceContainer() const { return audioResourceContainer; }
    AudioTrackContainer &getAudioTrackContainer() const { return owner; }
    std::shared_ptr<PlayListContainer> getPlayListContainer() const { return playListContainer; }
    std::shared_ptr<VoiceSourceContainer> getVoiceSourceContainer() const { return voiceSourceContainer; }
    std::shared_ptr<SelectionManager> getSelectionManager() const noexcept { return selectionManager; }
    
    /**
     * @brief Gets all audio resources associated with the track.
     * @return A vector of shared pointers to `AudioResource` instances.
     */
    std::vector<std::shared_ptr<AudioResource>> getAudioResources() const;
    
    
    // Streamable overrides:
    bool writeToJson (json& output) override;
    bool readFromJson (json& input, bool rebuild) override;
    /** Whether the last readFromJson() replaced the channels instead of
        reading them in place - see AudioTrackContainer::didLastReadRebuildStructure(). */
    bool didLastReadRebuildChannels() const { return lastReadRebuiltChannels; }
    /** Writes what writeToJson() writes but the name and view state, limited
        to one channel (its channel data, resources and clip gain); nullptr
        writes every channel. */
    bool writeChannelToJson (json& output, AudioChannel* audioChannel);
    /// For the resource groups channels were taken from, the group each got
    /// on the track the channels went to: see mergeChannelFromJson().
    using TransferredGroups = std::map<std::shared_ptr<ResourceGroup>, std::shared_ptr<ResourceGroup>>;

    /** Adds the channel written by writeChannelToJson() as this track's last
        one. `sourceGroups` are the resource groups of the track it was
        written from, as they were then.

        Each of them with a file on the channel goes to a group here, with
        its regions and clips, and `transferred` is told which:

        - the one `transferred` has for it: an earlier channel of the same
          group came the same way, so the channels of one clip arrive as one
          clip again;
        - or a group of this track whose clips lie where the group's clips
          do, one for one: the channel becomes a part of those clips, its
          file one more of the group's. They stay as they are - length,
          fades, speed and stretch are theirs, whatever the channel's clips
          had - and get the channel's clip gains. Two groups of one track
          never go to the same group this way: clips that lay one on the
          other there stay two clips;
        - or else a new group, its clips beside the ones the track has.

        Clips of the channel's track that have no file on the channel do not
        come along. */
    void mergeChannelFromJson(json& input,
                              const std::vector<std::shared_ptr<ResourceGroup>>& sourceGroups,
                              TransferredGroups& transferred);
    
    // Selectable override:
    void setSelected(bool bSelected) override;
    
    void setGain(float gain, int channelNumber);
    float getGain(int channelNumber) const;
    
    void setPan(float pan, int channelNumber);
    float getPan(int channelNumber) const;
    
    void setMute(bool bMute, int channelNumber);
    bool getMute(int channelNumber) const;
    
    void setSolo(bool bSolo, int channelNumber);
    bool getSolo(int channelNumber) const;
    
    void setChannelData(const int channelNumber, const AudioChannelData data);
    const AudioChannelData getChannelData(const int channelNumber) const;
    
    void setRecordEnabled(const int channelNumber, bool bEnabled);
    bool isRecordEnabled(const int channelNumber = -1);
    bool isRecording(const int channelNumber = -1) const;
    
    // Undo for one channel's mixer parameters (gain, pan, mute, solo,
    // monitor): onDragStart snapshots that channel's data, onDragEnd
    // records the change as one undo step - a no-op when nothing changed.
    void onDragStart(int channelNumber);
    void onDragEnd(const juce::String& transactionName = "Set Channel Parameter");
    
    // drag & drop:
    /// Places the selected regions in the play list, one behind the other,
    /// the first at the given place (see PlayListPlace).
    void dropSelectedAudioRegions(PlayListPlace place, int itemIndex);
    /// The regions dropSelectedAudioRegions() would place, in its order.
    std::vector<std::shared_ptr<AudioRegion>> getSelectedAudioRegions() const;
    /// The same in the order the drop at a position places them, one
    /// behind the other: by their id.
    std::vector<std::shared_ptr<AudioRegion>> getSelectedAudioRegionsById() const;
    /// Places the selected regions at `pos`, one after the other; false
    /// (and nothing placed) when no region is selected.
    bool dropSelectedAudioRegions(double pos, TimeContextType context);
    void dropPlayListItem(std::shared_ptr<PlayListItem> item,
                          double pos,
                          TimeContextType context,
                          bool newPlayListItem = false);
    
    // resource groups:
    std::shared_ptr<ResourceGroup> createNewResourceGroup();
    std::shared_ptr<ResourceGroup> createNewResourceGroup(const std::shared_ptr<ResourceGroup> otherResourceGroup);
    /// The region itself when it is this track's; for another track's, a
    /// region of this track made of it, with its files (a new resource group).
    std::shared_ptr<AudioRegion> regionOfThisTrack(std::shared_ptr<AudioRegion> region);
    /// A group of this track like `otherResourceGroup`: the same regions
    /// by name, start and end, and the same files on the same channels.
    std::shared_ptr<ResourceGroup> findExistingResourceGroup(const std::shared_ptr<ResourceGroup>& otherResourceGroup);
    std::shared_ptr<ResourceGroup> getDefaultResourceGroup() const;
    std::vector<std::shared_ptr<ResourceGroup>> getResourceGroups() const { return resourceGroupContainer->getObjects(); }
    
    // view/display state (colour, minimized, visible analysis, channel heights):
    AudioTrackViewState& getViewState() { return viewState; }
    const AudioTrackViewState& getViewState() const { return viewState; }

    std::list<std::shared_ptr<PositionableBase>> getPositionableItems() const;
    
    // objects:
    bool deleteSelectedObject(std::shared_ptr<Selectable> object, bool &rebuild);
    
    // channels:
    int getNumAudioTrackChannels() const;
    void ensureNumChannels(int channelsNeeded);
    std::shared_ptr<AudioChannel> addChannel();
    std::shared_ptr<AudioChannel> getChannel(int channelNumber) const;
    bool deleteChannel(AudioChannel* channel);
    /// Moves the channel in front of the one at `insertIndex` - the channel
    /// count puts it behind the last. Its files and clip gains go with it.
    void moveChannel(int channelNumber, int insertIndex);
    void deleteEmptyResourceGroups();
    void deleteUnusedResourceGroups();
    
    /// The files as one clip at the position, a channel for each channel of
    /// each file. On a clip that is there already they become further
    /// channels of it instead, unless `ontoClipAtPosition` is false.
    bool addAudioFiles(const juce::StringArray& filenames,
                       double positionClocks,
                       std::function<void (std::string)> callback,
                       bool undo,
                       bool ontoClipAtPosition = true);
    
    std::vector<std::shared_ptr<AudioResource>> addAudioFile (std::shared_ptr<ResourceGroup> resourceGroup,
                                                              const juce::File filename,
                                                              int &destChannel,
                                                              juce::String& error);
    
    std::shared_ptr<PlayListItem> createDefaultPlayListItem(std::shared_ptr<AudioResource> audioResource,
                                   std::shared_ptr<ResourceGroup> resourceGroup,
                                   double position,
                                   TimeContextType context);
    
    double getTotalLength(TimeContextType context) const;
    
    std::vector<DspClipData> getDspClipVector() const;
    
    std::shared_ptr<AudioRegion> getRegion(int rowNumber) const;
    const std::vector<std::shared_ptr<AudioRegion>> getRegions() const;
    int getAudioRegionId(std::shared_ptr<const AudioRegion> searchRegion) const;
    
    std::shared_ptr<AnalysisProvider> getAnalysisProvider() const { return analysisProvider; }
    /** The track's inserts: they see all its bus channels at once, at the track's channel count. */
    InsertChain& getTrackInserts() noexcept { return trackInserts; }
    
private:
    AudioTrackContainer &owner; ///< Reference to the owning container.
    AudioResourceContainer &audioResourceContainer; ///< Reference to the audio resource container.
    std::shared_ptr<PlayListContainer> playListContainer; ///< Shared pointer to the playlist container.
    std::shared_ptr<VoiceSourceContainer> voiceSourceContainer; ///< Shared pointer to the voice source container.
    std::shared_ptr<SelectionManager> selectionManager; ///< Shared pointer to the selection manager.
    std::shared_ptr<AnalysisProvider> analysisProvider;
public:
    std::shared_ptr<tResourceGroupContainer> resourceGroupContainer; ///< Shared pointer to the resource group container.
    std::shared_ptr<tAudioChannelContainer> audioChannelContainer; ///< Shared pointer to the audio channel container.

private:
    std::string name; ///< Name of the audio track.
    InsertChain trackInserts; ///< The track's insert effects (JSON key "inserts" of the track).
    AudioTrackViewState viewState { *this }; ///< View/display state of the audio track.
    std::unique_ptr<UndoableChannelAction> undoableChannelAction; ///< Pending channel-parameter undo step.
    bool lastReadRebuiltChannels = false; ///< Set by readFromJson(): the channels were replaced.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioTrack)
    
};

} // namespace audium

