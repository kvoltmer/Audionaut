//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <functional>
#include <optional>

#include <JuceHeader.h>
#include "Engine/Streamable.h"
#include "Engine/Effects/InsertChain.h"
#include "Engine/Effects/AuxBusContainer.h"
#include "Engine/TimeContext.h"
#include "Engine/Region/AudioRegionData.h"
#include "Engine/Group/AudioRegionAdapter.h"
#include "Engine/Selection/SelectionManager.h"
#include "Engine/Selection/ClipOverlayTarget.h"

namespace audium {

class AudioTrack;
class AudioChannel;
class AudioResourceContainer;
class AudioRegionContainer;
class AudiumEngine;
class TempoProvider;
class AudioRegion;
class VoiceSourceContainer;
class AudioResourceContainer;
class AudioBusInterface;
class TransportLoop;
class AnalysisProvider;
class MixerPlanner;

/**
 * @class AudioTrackContainer
 * @brief Manages a collection of audio tracks and their associated resources.
 *
 * The `AudioTrackContainer` class provides functionality for creating, managing, and
 * interacting with audio tracks. It supports undo/redo operations, selection management,
 * serialization, and broadcasting changes to listeners.
 */
class AudioTrackContainer : public juce::ActionBroadcaster, public juce::ChangeBroadcaster, public Streamable
{
public:
    /**
     * @brief Constructs an `AudioTrackContainer` instance.
     * @param undoManager_ Shared pointer to the undo manager.
     * @param tempoProvider_ Shared pointer to the tempo provider.
     * @param audioResourceContainer_ Shared pointer to the audio resource container.
     * @param voiceSourceContainer_ Shared pointer to the voice source container.
     * @param selectionManager_ Shared pointer to the selection manager.
     * @param audioBusInterface_ Shared pointer to the audio bus interface.
     * @param transportLoop_ Shared pointer to the transport loop.
     */
    AudioTrackContainer(std::shared_ptr<juce::UndoManager> undoManager_,
                        std::shared_ptr<TempoProvider> tempoProvider_,
                        std::shared_ptr<AudioResourceContainer> audioResourceContainer_,
                        std::shared_ptr<VoiceSourceContainer> voiceSourceContainer_,
                        std::shared_ptr<SelectionManager> selectionManager_,
                        std::shared_ptr<AudioBusInterface> audioBusInterface_,
                        std::shared_ptr<TransportLoop> transportLoop_,
                        std::shared_ptr<AnalysisProvider> analysisProvider_) :
        audioBusInterface(audioBusInterface_),
        undoManager(undoManager_),
        tempoProvider(tempoProvider_),
        audioResourceContainer(audioResourceContainer_),
        voiceSourceContainer(voiceSourceContainer_),
        selectionManager(selectionManager_),
        transportLoop(transportLoop_),
        analysisProvider(analysisProvider_),
        audioRegionAdapter(*this)
    {
    }

    /**
     * @brief Destructor for `AudioTrackContainer`.
     */
    ~AudioTrackContainer() override;

    /**
     * The planner that builds the mix plan from this container; wired by the
     * factory right after construction (the constructor has enough
     * collaborators). The chains of the tracks, channels and the master
     * create their effects through it and ask it for a plan when they change.
     */
    void setMixerPlanner(std::shared_ptr<MixerPlanner> planner);
    MixerPlanner* getMixerPlanner() const noexcept { return mixerPlanner.get(); }
    /** The inserts on the main mix, before master gain (JSON key "master_inserts"). */
    InsertChain& getMasterInserts() noexcept { return masterInserts; }

    /** The aux buses the channels send into (JSON key "aux_buses"); two from the start, see AuxBusContainer. */
    AuxBusContainer& getAuxBuses() noexcept { return auxBuses; }
    const AuxBusContainer& getAuxBuses() const noexcept { return auxBuses; }

    /** A new aux bus at the end of the strips, named "Aux <id>" without a name. */
    std::shared_ptr<AuxBus> addAuxBus(const std::string& name = {});

    /**
     * Removes the aux bus and every channel's send into it, in one plan.
     * False when there is no bus with the id.
     */
    bool removeAuxBus(int auxId);

    /**
     * @brief Sets the master gain for the container.
     * @param newGain The new master gain value.
     */
    void setMasterGain(const float newGain);

    /**
     * @brief Gets the current master gain.
     * @return The master gain value.
     */
    const float getMasterGain() const noexcept;

    /// The master balance, -1 (left) .. 1 (right), the aux returns' law; a mono main mix ignores it.
    void setMasterPan (float newPan);
    float getMasterPan() const noexcept { return masterPan; }

    /// The master mute: the main mix goes silent, the direct outs stay.
    void setMasterMute (bool mute);
    bool getMasterMute() const noexcept { return masterMute; }

    /**
     * @brief Creates a new audio track.
     * @param nameString The name of the new audio track.
     * @return A shared pointer to the created `AudioTrack`.
     */
    std::shared_ptr<AudioTrack> createNewAudioTrack(const juce::String nameString);

    /**
     * @brief Cleans up resources associated with the container.
     */
    void cleanup();

    /**
     * @brief Deletes an audio track.
     * @param track Pointer to the `AudioTrack` to delete.
     * @return True if the track was successfully deleted, false otherwise.
     */
    bool deleteAudioTrack(AudioTrack* track);

    /**
     * @brief Deletes an audio track.
     * @param track Shared pointer to the `AudioTrack` to delete.
     * @return True if the track was successfully deleted, false otherwise.
     */
    bool deleteAudioTrack(std::shared_ptr<AudioTrack> track);

    /**
     * @brief Deletes all selected objects in the container.
     */
    void deleteSelectedObjects();

    /**
     * @brief Deletes unused audio regions in the container.
     */
    void deleteUnusedRegions();

    /**
     * @brief Applies a snapshot taken with writeToJson() (undo/redo) and tells
     *        the UI and the scheduler that the container changed.
     * @param state The snapshot to apply; left unmodified.
     * @param rebuild Whether to rebuild the container during reading.
     * @return True if the operation succeeds, false otherwise.
     */
    bool restoreFromJson(const json& state, bool rebuild);

    /**
     * @brief Writes the container data to a JSON object.
     * @param output The JSON object to write to.
     * @return True if the operation succeeds, false otherwise.
     */
    bool writeToJson(json& output) override;

    /**
     * @brief Reads the container data from a JSON object.
     * @param input The JSON object to read from.
     * @param rebuild Whether to rebuild the container during reading.
     * @return True if the operation succeeds, false otherwise.
     */
    bool readFromJson(json& input, bool rebuild) override;

    /**
     * @brief Whether the last readFromJson() replaced tracks or channels
     * instead of reading them in place.
     *
     * The UI keys its track and channel components on those objects, so a
     * read that replaced them needs a rebuild (rebuildAll); a read that kept
     * them only needs a refresh (updateAll).
     */
    bool didLastReadRebuildStructure() const { return lastReadRebuiltStructure; }

    /**
     * @brief Counts the reads (readFromJson) this container has taken.
     *
     * A read may replace the track, clip and region objects, or give the
     * ones it keeps the state of others. Whoever holds on to such an object
     * across edits compares the count to learn whether it still stands for
     * what it stood for (see UndoablePlayListItemAction).
     */
    int getReadCount() const { return readCount; }

    int getNumItems() const { return static_cast<int>(audioTracks.size());}
    std::shared_ptr<AudioTrack> getAudioTrack(int index) const;
    int getAudioTrackId(std::shared_ptr<const AudioTrack> searchTrack) const;
    int getChannelOffset(std::shared_ptr<const AudioTrack> searchTrack) const;
    
    std::shared_ptr<AudioTrack> getDefaultGroup() const;

    std::shared_ptr<AudioBusInterface> getAudioBusInterface() const { return audioBusInterface; }

    const std::vector<std::shared_ptr<AudioTrack>> &getAudioTracks() const { return audioTracks; }
    
    juce::SparseSet<int> getSelectedRows() const;
    void setSelectedRows(juce::SparseSet<int>& selectedRows);
    
    std::shared_ptr<TempoProvider> getTempoProvider() const noexcept { return tempoProvider; }
    std::shared_ptr<juce::UndoManager> getUndoManager() const noexcept { return undoManager; }
    std::shared_ptr<VoiceSourceContainer> getVoiceSourceContainer() const noexcept { return voiceSourceContainer; }
    std::shared_ptr<SelectionManager> getSelectionManager() const noexcept { return selectionManager; }
    std::shared_ptr<TransportLoop> getTransportLoop() const noexcept { return transportLoop; }
    std::shared_ptr<AnalysisProvider> getAnalysisProvider() const noexcept { return analysisProvider; }

    /// Which clip currently shows an in-arrangement overlay editor (the
    /// stretch overlay). Session state with its own broadcaster - see
    /// ClipOverlayTarget.
    std::shared_ptr<ClipOverlayTarget> getClipOverlayTarget() const noexcept { return clipOverlayTarget; }
    
    AudioRegionAdapter &getAudioRegionAdapter() { return audioRegionAdapter; }
    
    /**
     * @brief Gets the total number of audio track channels in the container.
     * @return The number of audio track channels.
     */
    int getNumAudioTrackChannels() const;

    /**
     * @brief The channel count as published to the audio thread.
     *
     * getNumAudioTrackChannels() walks the track and channel vectors, which
     * the message thread grows and shrinks (add/remove track or channel,
     * undo replay, project reload) - the audio callback must never iterate
     * them. It reads this atomic instead, which every channel-count change
     * republishes (see publishNumAudioTrackChannels). Any thread, lock-free.
     */
    int getPublishedNumAudioTrackChannels() const noexcept
    {
        return publishedNumAudioTrackChannels.load(std::memory_order_acquire);
    }

    /**
     * @brief Republishes getNumAudioTrackChannels() for the audio thread.
     *
     * Message thread. Called by every path that changes a track's channel
     * count (AudioTrack::addChannel/deleteChannel/cleanup, track removal,
     * cleanup); a missed call only leaves the bus one block stale, never
     * outside [0, MAX_AUDIO_CHANNELS].
     */
    void publishNumAudioTrackChannels() noexcept;

    /**
     * @brief Re-sends the mixer state of the track at `firstTrack` and of
     *        every track after it to the bus.
     *
     * The bus keeps mixer state per bus channel (track channel offset +
     * channel), so adding or removing a channel or track moves every later
     * channel to another bus channel - its gain, pan, mute and solo have to
     * follow it there, or the channel now at the old index plays with them.
     * Bus channels from the current channel count up to `previousNumChannels`
     * are reset to defaults: a channel that takes one over later must not
     * inherit a removed channel's state (a stale solo silences every other
     * channel). Message thread.
     */
    void commitChannelLayout(std::size_t firstTrack, int previousNumChannels);

    /**
     * @brief Whether feeding a channel of `targetTrack` from `sourceTrack`
     *        would close a loop: the source is the target itself, or takes
     *        its own input from it, directly or through other tracks. A
     *        track renders after the tracks that feed it, so a loop has no
     *        order to render in.
     * @param targetTrack The id of the track that would take the input.
     * @param sourceTrack The id of the track that would feed it.
     */
    bool wouldCreateInputCycle(int targetTrack, int sourceTrack) const;

    /**
     * @brief Rewrites the track inputs after tracks or channels moved or
     *        went: `map` is given the track and channel an input points at
     *        and sets where they are now, or returns false when that source
     *        is gone - the channel then falls back to its hardware input.
     *        Commits the channels it changed; the caller holds the planner
     *        batch the layout change opened. Message thread.
     */
    void remapTrackInputs(const std::function<bool (int& track, int& channel)>& map);

    /**
     * @brief Checks if any channel in the container is soloed.
     * @return True if any channel is soloed, false otherwise.
     */
    bool anyChannelSolo() const;

    /**
     * @brief Gets a new color for an audio track.
     * @return The new color for the audio track.
     */
    juce::Colour getNewAudioTrackColour() const;
    /// The colours the next `count` calls of getNewAudioTrackColour() give
    /// to as many new tracks, without taking them: for showing tracks
    /// before they are made.
    std::vector<juce::Colour> peekNewAudioTrackColours(int count) const;
private:
    /// The colour the next track gets and how many steps of the rotation
    /// it takes - with the rotation `ahead` steps further than it is, and
    /// tracks of the colours `taken` beside the ones there are.
    std::pair<juce::Colour, int> nextAudioTrackColour(int ahead = 0, const std::vector<juce::Colour>& taken = {}) const;
public:

    /**
     * @brief Copies selected channels to a new track.
     * @param copyChannels Whether to copy the channels.
     */
    bool copySelectedChannelsToNewTrack(bool copyChannels = true);

    /**
     * @brief Moves channels to another track, in front of that track's
     *        channel at `insertIndex`. Its channel count, or anything past
     *        it, puts them behind the last; anything below 0 in front of
     *        the first.
     *
     * Each channel takes its mixer state, its files and the clips made of
     * them along. Where the track has clips at the places of the channel's
     * clips, one for one, the channel becomes a part of them, and they keep
     * their length, fades and speed; otherwise its clips lie beside the
     * track's (AudioTrack::mergeChannelFromJson()). They arrive one behind the
     * other, in the order they have in the project. Channels of the track
     * itself stay where they are. All of it is one undo step.
     *
     * Failed, with the reason for the user, and nothing changed: none of the
     * channels is on another track, one of their files cannot be opened or
     * is still being recorded, or - for a copy - the project has not that
     * many audio channels left. A move needs none: it takes each channel
     * off its track before the other track gets it when the project is full.
     *
     * @param copyChannels Leaves the channels on their own tracks as well.
     */
    juce::Result moveChannelsToTrack(const std::vector<std::shared_ptr<AudioChannel>>& audioChannels,
                                     std::shared_ptr<AudioTrack> targetTrack,
                                     int insertIndex,
                                     bool copyChannels = false);
private:
    /// Puts the channels onto the track `makeTargetTrack` gives, as its last
    /// ones or in front of its channel at `insertIndex`, as one undo step:
    /// what moveChannelsToTrack() and copySelectedChannelsToNewTrack() share.
    /// Channels of one clip are one clip again there, and a part of the
    /// clips the track has at their places (AudioTrack::mergeChannelFromJson()).
    /// Failed, and nothing changed, as moveChannelsToTrack() says.
    juce::Result transferChannels(const std::vector<std::shared_ptr<AudioChannel>>& audioChannels,
                                  const std::function<std::shared_ptr<AudioTrack>()>& makeTargetTrack,
                                  std::optional<int> insertIndex,
                                  bool copyChannels,
                                  const juce::String& transactionName);
public:

    /**
     * Makes every resource that plays @p currentFile play @p newFile instead:
     * locates a missing file, or replaces one that is there. @p newFile is
     * copied into the project's audio directory like an imported file. Regions
     * and clips stay as they are; a region reaching past the end of a shorter
     * file is cut back to it and starts where it started. One undo step.
     *
     * When @p currentFile was missing, the other missing files are located
     * along with it, each under its own name: from @p furtherFiles, or from
     * beside @p newFile. (A sandboxed app can read only what the user chose,
     * so the files beside it reach it through @p furtherFiles.)
     *
     * Failed, with the reason for the user, and nothing changed: no resource
     * plays @p currentFile, or @p newFile cannot be read as audio, has fewer
     * channels than the project uses of the file, or is so short that a
     * region would lie wholly past its end.
     */
    juce::Result relocateAudioFile(const juce::File& currentFile,
                                   const juce::File& newFile,
                                   const std::vector<juce::File>& furtherFiles = {});

    /**
     * @brief Adds audio files to the container.
     * @param filenames The filenames of the audio files to add.
     * @param positionClocks The position in transport clocks to add the files.
     * @param callback A callback function for handling errors or progress.
     * @return True if the files were successfully added, false otherwise.
     */
    bool addAudioFiles(const juce::StringArray& filenames,
                       double positionClocks,
                       std::function<void (std::string)> callback,
                       bool undo);

    /** How importAudioFiles() lays out more than one file. */
    enum class ImportPlacement
    {
        separateTracks,     ///< one track per file, all starting at the position
        stackedChannels,    ///< one new track, the files become channels of one clip
        backToBack          ///< one new track, the files follow each other, each a clip of its own
    };

    /**
     * @brief Imports audio files as one undo step, into new tracks or an existing one.
     * @param filenames The audio files to import.
     * @param positionClocks Where the (first) clip starts, in transport clocks.
     * @param placement How several files are laid out; ignored for a single file.
     * @param callback Receives the files that could not be imported, if any.
     * @param targetTrack An existing track to import into instead of new tracks.
     *        With separateTracks it takes the first file, as it takes a single
     *        one, and the tracks below it one each of the further files; files
     *        there is no track for get a new one each.
     * @param undo False when the caller makes the undo step itself.
     * @return The number of files imported.
     */
    int importAudioFiles(const juce::StringArray& filenames,
                         double positionClocks,
                         ImportPlacement placement,
                         std::function<void (std::string)> callback,
                         std::shared_ptr<AudioTrack> targetTrack = nullptr,
                         bool undo = true);
    
    std::shared_ptr<AudioBusInterface> audioBusInterface; ///< Shared pointer to the audio bus interface.
    std::shared_ptr<ClipOverlayTarget> clipOverlayTarget = std::make_shared<ClipOverlayTarget>();

    std::vector<std::shared_ptr<AudioTrack>> audioTracks; ///< Vector of shared pointers to audio tracks.
    
private:
    std::shared_ptr<juce::UndoManager> undoManager; ///< Shared pointer to the undo manager.
    std::shared_ptr<TempoProvider> tempoProvider; ///< Shared pointer to the tempo provider.
    std::shared_ptr<AudioResourceContainer> audioResourceContainer; ///< Shared pointer to the audio resource container.
    std::shared_ptr<VoiceSourceContainer> voiceSourceContainer; ///< Shared pointer to the voice source container.
    std::shared_ptr<SelectionManager> selectionManager; ///< Shared pointer to the selection manager.
    std::shared_ptr<TransportLoop> transportLoop; ///< Shared pointer to the transport loop.
    std::shared_ptr<AnalysisProvider> analysisProvider; ///< Shared analysis provider (owns the analysis cache).

    float masterGain = 1.f; ///< Master gain value.
    float masterPan = 0.f; ///< Master balance, -1..1.
    bool masterMute = false; ///< Master mute.
    std::shared_ptr<MixerPlanner> mixerPlanner; ///< Builds and publishes the mix plan; see setMixerPlanner().
    InsertChain masterInserts; ///< The main mix's insert effects.
    AuxBusContainer auxBuses; ///< The aux buses, in strip order.
    std::atomic<int> publishedNumAudioTrackChannels { 0 }; ///< Channel count as the audio thread reads it.
    bool lastReadRebuiltStructure = false; ///< Set by readFromJson(): tracks or channels were replaced.
    int readCount = 0; ///< Number of readFromJson() calls; see getReadCount().

    AudioRegionAdapter audioRegionAdapter; ///< Audio region adapter for managing regions.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioTrackContainer)
};

} // namespace audium

