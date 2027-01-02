//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once
#include <vector>
#include <memory>
#include <JuceHeader.h>

#include "Engine/Resource/AudioResource.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/ResourceGroup.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Project/ProjectDirectories.h"
#include "Engine/Resource/audium_AudioThumbnail.h"
#include <map>

namespace audium {

class VoiceSourceContainer;
class AudiumEngine;
class AnalysisWorker;
class UserPrompter;

/**
 * @class AudioResourceContainer
 * @brief Manages audio resources, including their creation, retrieval, and removal.
 *
 * The `AudioResourceContainer` class provides functionality to manage audio resources
 * in the Audionaut application. It handles operations such as adding, removing, and
 * finding audio resources, as well as managing their associated tracks and groups.
 */
class AudioResourceContainer : public juce::ActionBroadcaster
{
public:
    /**
     * @brief Constructs an `AudioResourceContainer` with the specified dependencies.
     * @param audioDeviceManager_ A shared pointer to the `AudioDeviceManager`.
     * @param formatManager_ A shared pointer to the `AudioFormatManager`.
     * @param audioThumbnailCache_ A shared pointer to the `AudioThumbnailCache`.
     * @param tempoProvider_ A shared pointer to the `TempoProvider`.
     * @param voiceSourceContainer_ A shared pointer to the `VoiceSourceContainer`.
     * @param analysisWorker_ A shared pointer to the background `AnalysisWorker`.
     * @param userPrompter_ The host's channel to the user (see UserPrompter).
     * @param projectDirectories_ The engine's project and temp directories (see ProjectDirectories).
     */
    AudioResourceContainer(std::shared_ptr<juce::AudioDeviceManager> audioDeviceManager_,
                           std::shared_ptr<juce::AudioFormatManager> formatManager_,
                           std::shared_ptr<juce::AudioThumbnailCache> audioThumbnailCache_,
                           std::shared_ptr<TempoProvider> tempoProvider_,
                           std::shared_ptr<VoiceSourceContainer> voiceSourceContainer_,
                           std::shared_ptr<AnalysisWorker> analysisWorker_,
                           std::shared_ptr<UserPrompter> userPrompter_,
                           std::shared_ptr<ProjectDirectories> projectDirectories_) :
        audioDeviceManager(audioDeviceManager_),
        formatManager(formatManager_),
        audioThumbnailCache(audioThumbnailCache_),
        tempoProvider(tempoProvider_),
        voiceSourceContainer(voiceSourceContainer_),
        analysisWorker(analysisWorker_),
        userPrompter(userPrompter_),
        projectDirectories(projectDirectories_)
    {
        jassert(userPrompter != nullptr);
        jassert(projectDirectories != nullptr);
        formatManager->registerBasicFormats();
        thread->startThread();
    }
    

    /**
     * @brief Destructor for `AudioResourceContainer`.
     */
    ~AudioResourceContainer();

    /**
     * @brief Deletes the session's temporary project directory. A no-op on a
     *        container whose directories are borrowed from a live session.
     */
    void deleteTemporaryProjectDirectory();

    /** The engine's project and temp directories (shared with the file store). */
    std::shared_ptr<ProjectDirectories> getProjectDirectories() const { return projectDirectories; }

    /** See ProjectDirectories::getSerializationBaseDirectory. */
    juce::File getSerializationBaseDirectory() const { return projectDirectories->getSerializationBaseDirectory(); }

    /**
     * @brief Whether clips build their playback chain (voice sources).
     *
     * A session that only edits the model - the CLI's and the agent host's
     * non-rendering verbs - never plays a clip, yet every clip it loads
     * would build and prefill a read-ahead chain, which on a long MP3 is
     * most of a verb's time. Off, PlayListItem::init() leaves clips without
     * voice sources; nothing may render on such an engine. On by default.
     */
    void setTransportSourcesEnabled(bool shouldCreate) noexcept { transportSourcesEnabledFlag = shouldCreate; }
    bool transportSourcesEnabled() const noexcept { return transportSourcesEnabledFlag; }
    
    /**
     * @brief Creates the session's temporary project directory.
     * @param reset Whether to delete an existing one first (only when owned).
     * @return True if the directory was successfully created, false otherwise.
     */
    bool createTemporaryProjectDirectory(bool reset);

    /**
     * @brief Retrieves the directory for audio files within the project.
     * @param projectRoot The root directory of the project.
     * @return The audio file directory as a `juce::File`.
     */
    static const juce::File getAudioFileDirectory(const juce::File projectRoot);

    /**
     * @brief Retrieves the open project's audio file directory.
     * @return The audio file directory as a `juce::File`.
     */
    const juce::File getAudioFileDirectory() const;

    /**
     * @brief Names the file a recording take goes to.
     * @param audioDirectory The audio directory it goes to.
     * @param take The take's number, counted from 1 (Recording::getCurrentTake).
     * @param channel The channel's index, counted from 0.
     */
    static const juce::File getAudioRecordingFile(const juce::File& audioDirectory,
                                                  const int take,
                                                  const int channel);

    
    bool isAudioFileCurrentlyLoaded(const juce::File audioFile) const;
    
    /**
     * @brief Copies the currently loaded audio files between directories.
     *        Files are copied, never moved, so the source directory is left
     *        intact; the caller decides when the originals are obsolete.
     * @param sourceDirectory The source directory.
     * @param destinationDirectory The destination directory.
     * @param copiedFiles Receives every file created in the destination, so
     *        a save that fails later can remove them again.
     * @return False on the first file that couldn't be copied.
     */
    bool copyAudioFiles(const juce::File sourceDirectory,
                        const juce::File destinationDirectory,
                        juce::Array<juce::File>& copiedFiles);

    /**
     * @brief Changes the paths of audio files to a new directory.
     * @param newPath The new directory path.
     */
    void changeAudioFilePaths(const juce::File newPath);

    /**
     * @brief Copies an audio file to the audio file directory if needed.
     * @param url The URL of the audio file.
     */
    bool copyToAudioFileDirectoryIfNeeded(juce::URL &url);

    /**
     * @brief Finds an audio resource with the specified URL.
     * @param url The URL of the audio resource.
     * @return A shared pointer to the `AudioResource`, or nullptr if not found.
     */
    std::shared_ptr<AudioResource> findResourceWithUrl(juce::URL url) const;

    /**
     * @brief Retrieves an `AudioFormatReader` for the specified URL.
     * @param url The URL of the audio file. This method may modify the URL.
     * @return A shared pointer to the `AudioFormatReader`.
     */
    std::shared_ptr<juce::AudioFormatReader> getAudioFormatReaderForUrl(juce::URL &url);

    /**
     * @brief Opens a further decoder on a file that cannot be memory-mapped.
     *
     * A compressed file's decoder keeps a position, and some decode
     * differently after a seek than when they read straight through. Every
     * cursor that plays such a file therefore takes a decoder of its own
     * (see VoiceSource) instead of taking turns on the resource's. Static,
     * as a voice opens its standby decoder on the read-ahead thread and may
     * by then have outlived the container.
     * @param formatManager The formats to pick the decoder from.
     * @param url The URL of the audio file.
     * @return The reader, or nullptr when the file cannot be opened.
     */
    static std::shared_ptr<juce::AudioFormatReader> openStreamingReader(const juce::AudioFormatManager& formatManager,
                                                                        const juce::URL& url);

    /**
     * @brief Adds a new audio resource.
     * @param url The URL of the audio file.
     * @param audioFormatReader A shared pointer to the `AudioFormatReader`.
     * @param track A shared pointer to the associated `AudioTrack`.
     * @param resourceGroup A shared pointer to the associated `ResourceGroup`.
     * @param destChannel The destination channel index (default: -1).
     * @param sourceChannel The source channel index (default: -1).
     * @param missing True for a file the project names but that could not be
     *        opened (no reader then); false with no reader is a recording placeholder.
     * @return A shared pointer to the created `AudioResource`.
     */
    std::shared_ptr<AudioResource> addAudioResource(juce::URL url,
                                                    std::shared_ptr<juce::AudioFormatReader> audioFormatReader,
                                                    std::shared_ptr<AudioTrack> track,
                                                    std::shared_ptr<ResourceGroup> resourceGroup,
                                                    int destChannel = -1,
                                                    int sourceChannel = -1,
                                                    bool missing = false);

    /**
     * @brief The files the project names but that could not be opened, each once.
     */
    std::vector<juce::File> getMissingAudioFiles() const;

    /**
     * @brief Creates a transport source for the specified audio resource.
     * @param audioResource A shared pointer to the `AudioResource`.
     * @return A shared pointer to the created `VoiceSource`.
     */
    std::shared_ptr<VoiceSource> createTransportSourceForAudioResource(std::shared_ptr<AudioResource> audioResource);

    /**
     * @brief Removes the specified audio resource.
     * @param resource A shared pointer to the `AudioResource` to remove.
     */
    void removeAudioResource(std::shared_ptr<AudioResource> resource);

    /**
     * @brief Removes all audio resources associated with the specified track.
     * @param track A pointer to the `AudioTrack`.
     */
    void removeAudioResourcesForTrack(AudioTrack *track);

    /**
     * @brief Retrieves the number of audio resources.
     * @return The number of audio resources.
     */
    int getNumAudioResources() const;

    /**
     * @brief Cleans up the container by removing unused resources.
     */
    void cleanup();
    
    // audio files in the project's audio directory that json doesn't reference
    std::vector<juce::File> findObsoleteAudioFiles(const json &json);

    /** Asks the user and moves the given files to the trash. Without a user
        (headless prompter) the question is declined and the files stay. */
    void trashRedundantFiles(const std::vector<juce::File>& redundantFiles);
    
    // delete obsolete files which are not currently loaded
    void deleteObsoleteAudioFiles(const juce::File projectDirectory);

    
    juce::File getCurrentAudioFileDirectory();

    /**
     * @brief Retrieves audio resources associated with the specified track.
     * @param track A pointer to the `AudioTrack`.
     * @return A vector of shared pointers to `AudioResource` objects.
     */
    std::vector<std::shared_ptr<AudioResource>> getAudioResourcesForTrack(AudioTrack *track) const;

    /**
     * @brief Retrieves audio resources within the specified subgroup.
     * @param resourceGroup A pointer to the `ResourceGroup`.
     * @return A vector of shared pointers to `AudioResource` objects.
     */
    std::vector<std::shared_ptr<AudioResource>> getAudioResourcesForResourceGroup(const ResourceGroup *resourceGroup) const;

    /**
     * @brief Retrieves the audio track associated with the specified resource.
     * @param resource A shared pointer to the `AudioResource`.
     * @return A shared pointer to the `AudioTrack`.
     */
    std::shared_ptr<AudioTrack> getAudioTrackForResource(std::shared_ptr<AudioResource> resource) const;

    /**
     * @brief Retrieves all audio tracks in the container.
     * @return A vector of shared pointers to `AudioTrack` objects.
     */
    std::vector<std::shared_ptr<AudioTrack>> getAudioTracks() const;

    /**
     * @brief Handles the deletion of a channel from a track.
     * @param audioTrack A pointer to the `AudioTrack`.
     * @param channel A pointer to the `AudioChannel`.
     */
    void onDeleteChannel(AudioTrack* audioTrack, AudioChannel* channel);
    
    /**
     * @brief Retrieves the `AudioFormatManager`.
     * @return A shared pointer to the `AudioFormatManager`.
     */
    std::shared_ptr<juce::AudioFormatManager> getAudioFormatManager() const { return formatManager; }
    
    /**
     * @brief Retrieves the `AudioThumbnailCache`.
     * @return A shared pointer to the `AudioThumbnailCache`.
     */
    std::shared_ptr<juce::AudioThumbnailCache> getAudioThumbnailCache() const { return audioThumbnailCache; }

    /**
     * @brief Returns the thumbnail of a file-based resource, one per file.
     *
     * The level data is the whole file at 64 samples per point (~2 MB for a
     * 7-minute stereo file). The two channel resources of a stereo file and
     * every clip cut from it share one thumbnail; the views own it, this
     * container only finds it again while a view still holds it.
     * @return nullptr for resources without a reader (live recordings).
     */
    std::shared_ptr<AudioThumbnail> getThumbnailForResource(const std::shared_ptr<AudioResource>& resource);

    /**
     * The same for an audio file that is no resource of the project (yet):
     * one dragged in from outside, to show what a drop would bring.
     * @return nullptr when the file cannot be read as audio.
     */
    std::shared_ptr<AudioThumbnail> getThumbnailForFile(const juce::File& file);
    
    /**
     * @brief Retrieves the `TempoProvider`.
     * @return A shared pointer to the `TempoProvider`.
     */
    std::shared_ptr<TempoProvider> getTempoProvider() const { return tempoProvider; }
    
    /**
     * @brief Retrieves the `AudioDeviceManager`.
     * @return A shared pointer to the `AudioDeviceManager`.
     */
    std::shared_ptr<juce::AudioDeviceManager> getAudioDeviceManager() const { return audioDeviceManager; }

    /**
     * @brief Retrieves the background `AnalysisWorker`.
     * @return A shared pointer to the `AnalysisWorker`.
     */
    std::shared_ptr<AnalysisWorker> getAnalysisWorker() const { return analysisWorker; }

    /**
     * @brief Queues the given analyses for every file of @p track.
     *
     * An explicit request: it runs even while automatic analysis is off, and
     * for types the automatic analysis leaves out. What the cache already
     * holds is not queued again; files still recording or missing are skipped.
     *
     * @return The number of newly queued jobs.
     */
    int requestAnalysisForTrack(AudioTrack *track, const std::vector<AnalysisType>& types) const;
    
    /**
     * @typedef tAudioTrackPair
     * @brief A type alias for a pair of `AudioTrack` and `AudioResource`.
     */
    typedef std::pair<std::shared_ptr<AudioTrack>, std::shared_ptr<AudioResource>> tAudioTrackPair;
    
    /**
     * @brief Retrieves the read-ahead thread.
     *
     * Shared: a voice source keeps a reference for as long as its read-ahead
     * buffers are registered with the thread. Voices retired while still
     * rendering are released after this container's members (it co-owns the
     * VoiceSourceContainer), so the thread must outlive them rather than the
     * other way round - unregistering from a destroyed thread faults.
     * @return The `TimeSliceThread`.
     */
    std::shared_ptr<juce::TimeSliceThread> getReadAheadThread() const { return thread; }
    
    
    void onRecordingFinished();
    
private:
    /// False on a session that edits the model without ever rendering.
    bool transportSourcesEnabledFlag = true;

    /// Cancels pending background analysis of the file unless another loaded
    /// resource still references it.
    void cancelAnalysisIfUnloaded(const juce::File& audioFile);

    /// List of pairs of audio tracks and resources.
    std::list<tAudioTrackPair> audioResources;

    /// Shared pointer to the `AudioDeviceManager`.
    std::shared_ptr<juce::AudioDeviceManager> audioDeviceManager;

    /// Shared pointer to the `AudioFormatManager`.
    std::shared_ptr<juce::AudioFormatManager> formatManager;

    /// Shared pointer to the `AudioThumbnailCache`.
    std::shared_ptr<juce::AudioThumbnailCache> audioThumbnailCache;

    /// One thumbnail per file URL, held weakly: the views own them.
    std::map<juce::String, std::weak_ptr<AudioThumbnail>> sharedThumbnails;
    /// The thumbnail kept under this key, or a new one that giveSource gives
    /// its audio; nullptr when that says there is none.
    std::shared_ptr<AudioThumbnail> getSharedThumbnail(const juce::String& key,
                                                       const std::function<bool (AudioThumbnail&)>& giveSource);

    /// Shared pointer to the `TempoProvider`.
    std::shared_ptr<TempoProvider> tempoProvider;

    /// Shared pointer to the `VoiceSourceContainer`.
    std::shared_ptr<VoiceSourceContainer> voiceSourceContainer;

    /// Background worker that analyses newly added audio resources off-thread.
    std::shared_ptr<AnalysisWorker> analysisWorker;

    /// The host's channel to the user: asks before files go to the trash.
    std::shared_ptr<UserPrompter> userPrompter;

    /// The engine's project and temp directories.
    std::shared_ptr<ProjectDirectories> projectDirectories;

    /// Thread for read-ahead operations, co-owned by the voice sources reading through it.
    std::shared_ptr<juce::TimeSliceThread> thread = std::make_shared<juce::TimeSliceThread> ("read ahead thread");

    
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AudioResourceContainer)
};

} // namespace audium
