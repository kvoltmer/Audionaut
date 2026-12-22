//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/AudiumEngine.h"
#include "Engine/ActionMessages.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Undo/UndoableContainerAction.h"
#include "Engine/Undo/UndoableEdit.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/PlayList/TransportLoop.h"
#include "Engine/Group/WaveFormColours.h"
#include "Engine/Effects/MixerPlanner.h"

namespace audium {

AudioTrackContainer::~AudioTrackContainer()
{
    if (mixerPlanner != nullptr)
        mixerPlanner->setSource(nullptr);
    undoManager = nullptr;
    jassert(audioTracks.empty());
}

void AudioTrackContainer::setMixerPlanner(std::shared_ptr<MixerPlanner> planner)
{
    mixerPlanner = std::move(planner);
    masterInserts.setPlanner(mixerPlanner.get());
    auxBuses.setPlanner(mixerPlanner.get());
    if (mixerPlanner != nullptr)
        mixerPlanner->setSource(this);
}

std::shared_ptr<AuxBus> AudioTrackContainer::addAuxBus(const std::string& name)
{
    return auxBuses.add(name);
}

bool AudioTrackContainer::removeAuxBus(int auxId)
{
    if (auxBuses.get(auxId) == nullptr)
        return false;

    // the sends into it go with it: a send into a bus that is not there
    // would be silent, and come back with the bus through undo anyway
    MixerPlanner::ScopedBatch planBatch (mixerPlanner.get());
    for (auto& track : audioTracks)
        for (auto& channel : track->audioChannelContainer->getObjects())
            channel->sends.remove(auxId);
    return auxBuses.remove(auxId);
}

void AudioTrackContainer::setMasterGain(const float newGain)
{
    if (std::abs(newGain - masterGain) > 0.f) {
        masterGain = newGain;
        audioBusInterface->setMasterGain(newGain);
    }
}

const float AudioTrackContainer::getMasterGain() const noexcept
{
    return masterGain;
}

void AudioTrackContainer::setMasterPan (const float newPan)
{
    const auto clamped = juce::jlimit (-1.f, 1.f, newPan);
    if (std::abs (clamped - masterPan) > 0.f) {
        masterPan = clamped;
        audioBusInterface->setMasterPan (clamped);
    }
}

void AudioTrackContainer::setMasterMute (const bool mute)
{
    if (mute != masterMute) {
        masterMute = mute;
        audioBusInterface->setMasterMute (mute);
    }
}

void AudioTrackContainer::cleanup()
{
    MixerPlanner::ScopedBatch planBatch (mixerPlanner.get());
    selectionManager->clear();
    voiceSourceContainer->cleanup();
    audioResourceContainer->cleanup();

    const auto previousNumChannels = getNumAudioTrackChannels();
    for (auto track : audioTracks)
    {
        track->cleanup();
    }
    audioTracks.clear();
    // the main mix's inserts go with the project they belong to: the plan
    // built when the batch closes has no master chain either
    masterInserts.clear();
    // ... and so do its gain, balance and mute: the next project starts at unity, centred and unmuted
    setMasterGain (1.f);
    setMasterPan (0.f);
    setMasterMute (false);
    // the next project starts with the two aux buses every project has
    auxBuses.resetToDefaults();
    publishNumAudioTrackChannels();
    commitChannelLayout(0, previousNumChannels);
}

std::shared_ptr<AudioTrack> AudioTrackContainer::getAudioTrack(int index) const
{
    if (index >= 0 && index < audioTracks.size())
    {
        return audioTracks[index];
    }
    return nullptr;
}

int AudioTrackContainer::getAudioTrackId(std::shared_ptr<const AudioTrack> searchTrack) const
{
    auto it = std::find(audioTracks.begin(), audioTracks.end(), searchTrack);
    if (it != audioTracks.end())
        return static_cast<int>(std::distance(audioTracks.begin(), it));
    
    return -1; // not found
}

int AudioTrackContainer::getChannelOffset(std::shared_ptr<const AudioTrack> searchTrack) const
{
    int numChannels = 0;
    for (const auto& track : audioTracks) {
        if (track == searchTrack)
            return numChannels;
        
        numChannels += track->getNumAudioTrackChannels();
    }
    return numChannels;
}

std::shared_ptr<AudioTrack> AudioTrackContainer::createNewAudioTrack(const juce::String nameString)
{
    MixerPlanner::ScopedBatch planBatch (mixerPlanner.get());
    auto audioTrack = AudioTrackFactory::createAudioTrack(*this, audioResourceContainer);
    if (nameString.isEmpty())
    {
        audioTrack->setAudioTrackName(juce::String("Track ") + juce::String(audioTracks.size() + 1));
    }
    else
    {
        audioTrack->setAudioTrackName(nameString);
    }
    audioTracks.push_back(audioTrack);
    return audioTrack;
}

bool AudioTrackContainer::deleteAudioTrack(AudioTrack* track)
{
    auto it = std::find_if(audioTracks.begin(), audioTracks.end(), [track](const auto& item) {
        return item.get() == track;
    });
    
    if (it != audioTracks.end()) {
        MixerPlanner::ScopedBatch planBatch (mixerPlanner.get());
        const auto previousNumChannels = getNumAudioTrackChannels();
        const auto index = static_cast<std::size_t>(std::distance(audioTracks.begin(), it));

        track->cleanup();
        audioTracks.erase(it);

        // a track id is a position: the inputs taken from the tracks below
        // follow them up, the ones taken from this track have lost their source
        const auto removed = static_cast<int>(index);
        remapTrackInputs([removed] (int& sourceTrack, int&) {
            if (sourceTrack == removed)
                return false;
            if (sourceTrack > removed)
                --sourceTrack;
            return true;
        });

        publishNumAudioTrackChannels();
        commitChannelLayout(index, previousNumChannels);
        return true;
    }
    
    return false;
}

bool AudioTrackContainer::deleteAudioTrack(std::shared_ptr<AudioTrack> track)
{
    return deleteAudioTrack(track.get());
}

void AudioTrackContainer::deleteSelectedObjects()
{
    // Undo: store old state
    auto action = std::make_unique<audium::UndoableContainerAction>(*this);
    auto rebuild = false;
    auto objects = selectionManager->getSelectedObjects();
    
    for (auto object : objects) {
        if (auto track = dynamic_cast<AudioTrack*>(object.get())) {
            deleteAudioTrack(track);
        }
        else {
            for (auto track : audioTracks) {
                track->deleteSelectedObject(object, rebuild);
            }
        }
    }
    
    selectionManager->clear();
    
    // Undo: store new state and perform
    action->storeNewState();
    action->rebuild = rebuild;
    undoManager->perform(action.release(), "Delete Selected Objects(s)");
    undoManager->beginNewTransaction();
    
}

void AudioTrackContainer::deleteUnusedRegions()
{
    applyAsUndoableEdit(*this, [this]
    {
        for (auto track : audioTracks) {
            for (auto resourceGroup : track->getResourceGroups()) {
                resourceGroup->getAudioRegionContainer()->deleteUnusedRegions();
            }
            track->deleteUnusedResourceGroups();
        }
        return true;
    },
    "Delete Unused Regions");
}

bool AudioTrackContainer::restoreFromJson (const json& state, bool rebuild)
{
    // readFromJson may modify what it reads - the snapshot is applied again on redo
    auto input = state;
    if (readFromJson(input, rebuild)) {
        // change message for UI
        sendActionMessage(rebuild ? rebuildAll : updateAll);
        
        // change message for Scheduler
        sendChangeMessage();
        return true;
    }
    return false;
}

bool AudioTrackContainer::writeToJson (json& output)
{
    for (auto& track : audioTracks) {
        json j;
        track->writeToJson(j);
        output["audio_tracks"] += j;
    }
    output["master_gain"] = getMasterGain();
    output["master_pan"] = getMasterPan();
    output["master_mute"] = getMasterMute();
    masterInserts.writeToJson(output, "master_inserts");
    auxBuses.writeToJson(output, "aux_buses");
    output["loop_data"] = transportLoop->getLoopData();
    
    return true;
}

bool AudioTrackContainer::readFromJson (json& input, bool rebuild)
{
    ++readCount;

    // one plan for the whole read, after every chain and channel is in
    MixerPlanner::ScopedBatch planBatch (mixerPlanner.get());

    // The insert editors' windows are no part of an edit. A read that replaces the tracks replaces their
    // slots, and the new ones would take their windows from what is read (an undo step's snapshot, an
    // agent's state, the file a reload reads): a window closed since would open again, a moved one jump
    // back. So the tracks there are now hand their windows to the tracks of the same name the read leaves
    // - names, as a track has nothing else to be known by, and positions shift where a track comes or
    // goes; of two tracks with one name the first takes the first's. A slot the read brings back keeps
    // what was read, and so does every slot of a project opened: nothing is there before it.
    struct TrackWindows
    {
        juce::String trackName;
        std::vector<InsertChain::EditorWindow> windows;
        bool given = false;
    };
    std::vector<TrackWindows> windowsBefore;
    for (const auto& track : audioTracks)
        windowsBefore.push_back ({ track->getAudioTrackName(), track->getTrackInserts().getEditorWindows() });

    json jsonTracks;
    if (input.contains("audio_tracks")) {
        jsonTracks = input["audio_tracks"];
    }
    else if (input.contains("groups")) {
        jsonTracks = input["groups"];
    }
    
    // fallback to rebuild:
    if (!rebuild && jsonTracks.size() != audioTracks.size())
        rebuild = true;

    lastReadRebuiltStructure = rebuild;

    if (rebuild) {
        cleanup();
        jassert(audioTracks.size() == 0);
    }
    
    if (input.contains("master_gain")) {
        setMasterGain(input.at("master_gain").get<float>());
    }
    else {
        setMasterGain(1.f);
    }
    setMasterPan (input.contains ("master_pan") ? input.at ("master_pan").get<float>() : 0.f);
    setMasterMute (input.contains ("master_mute") ? input.at ("master_mute").get<bool>() : false);
    masterInserts.readFromJson(input, "master_inserts");
    auxBuses.readFromJson(input, "aux_buses");
    
    int count = 0;
    for (auto& jsonElement : jsonTracks) {
        std::shared_ptr<AudioTrack> audioTrack = nullptr;
        if (rebuild) {
            audioTrack = AudioTrackFactory::createAudioTrack(*this, audioResourceContainer);
            audioTracks.push_back(audioTrack);
        }
        else {
            audioTrack = audioTracks[count];
        }
        
        if ( !audioTrack->readFromJson(jsonElement, rebuild))
            return false;

        // a track that had to replace its channels changes the structure
        // the UI is keyed on just as a replaced track does
        if (audioTrack->didLastReadRebuildChannels())
            lastReadRebuiltStructure = true;

        count++;
    }
    
    if (input.contains("loop_data")) {
        transportLoop->setLoopData(input["loop_data"].get<LoopData>());
    }

    for (const auto& track : audioTracks)
    {
        const auto before = std::find_if (windowsBefore.begin(), windowsBefore.end(), [&] (const TrackWindows& candidate)
                                          { return ! candidate.given && candidate.trackName == track->getAudioTrackName(); });
        if (before == windowsBefore.end())
            continue;
        before->given = true;
        track->getTrackInserts().setEditorWindows (before->windows);
    }
    
    return true;
}

std::shared_ptr<AudioTrack> AudioTrackContainer::getDefaultGroup() const
{
    // returns the first selected track
    for (auto track : audioTracks)
    {
        if (track->isSelected())
            return track;
    }
    
    // in case nothing is selected the first track is returned
    if (audioTracks.size() > 0)
    {
        return audioTracks[0];
    }
    
    return nullptr;
}

juce::SparseSet<int> AudioTrackContainer::getSelectedRows() const
{
    juce::SparseSet<int> result;
    for (auto i = 0; i < getNumItems(); i++)
    {
        if (getAudioTrack(i) != nullptr &&
            getAudioTrack(i)->isSelected())
        {
            result.addRange ({i, i + 1});
        }
    }
    return result;
}

void AudioTrackContainer::setSelectedRows(juce::SparseSet<int>& selectedRows)
{
    getSelectionManager()->deselectAll();
    for (auto i = 0; i < selectedRows.size(); i++) {
        if (auto track = getAudioTrack(selectedRows[i])) {
            track->setSelected(true);
        }
    }
}

int AudioTrackContainer::getNumAudioTrackChannels() const
{
    int channels = 0;
    for (const auto& track : audioTracks) {
        channels += track->getNumAudioTrackChannels();
    }
    return channels;
}

void AudioTrackContainer::publishNumAudioTrackChannels() noexcept
{
    publishedNumAudioTrackChannels.store(getNumAudioTrackChannels(), std::memory_order_release);

    // every path that adds or removes a channel or a track comes through
    // here: the plan's channel and track lists follow. The paths open a
    // planner batch, so the plan is built and posted once, after the layout
    // they commit next, and the render thread takes both over together.
    if (mixerPlanner != nullptr)
        mixerPlanner->requestRebuild();
}

void AudioTrackContainer::commitChannelLayout(std::size_t firstTrack, int previousNumChannels)
{
    for (auto t = firstTrack; t < audioTracks.size(); ++t)
        for (auto& channel : audioTracks[t]->audioChannelContainer->getObjects())
            channel->commitChannelData();

    for (auto busChannel = getNumAudioTrackChannels(); busChannel < previousNumChannels; ++busChannel)
        audioBusInterface->setChannelData(busChannel, AudioChannelData());
}

bool AudioTrackContainer::wouldCreateInputCycle(int targetTrack, int sourceTrack) const
{
    // from the source back along the inputs: reaching the target closes the loop
    std::vector<int> pending { sourceTrack };
    std::vector<bool> visited(audioTracks.size(), false);

    while (! pending.empty()) {
        const auto id = pending.back();
        pending.pop_back();
        if (id == targetTrack)
            return true;

        const auto track = getAudioTrack(id);
        if (track == nullptr || visited[static_cast<std::size_t>(id)])
            continue;
        visited[static_cast<std::size_t>(id)] = true;

        for (const auto& channel : track->audioChannelContainer->getObjects())
            if (channel->data.hasTrackInput())
                pending.push_back(channel->data.inputTrack);
    }

    return false;
}

void AudioTrackContainer::remapTrackInputs(const std::function<bool (int& track, int& channel)>& map)
{
    for (auto& track : audioTracks) {
        for (auto& channel : track->audioChannelContainer->getObjects()) {
            auto& data = channel->data;
            if (! data.hasTrackInput())
                continue;

            auto sourceTrack = data.inputTrack;
            auto sourceChannel = data.inputTrackChannel;
            if (! map(sourceTrack, sourceChannel)) {
                sourceTrack = -1;
                sourceChannel = 0;
            }

            if (sourceTrack != data.inputTrack || sourceChannel != data.inputTrackChannel) {
                data.inputTrack = sourceTrack;
                data.inputTrackChannel = sourceChannel;
                channel->commitChannelData();
            }
        }
    }

    if (mixerPlanner != nullptr)
        mixerPlanner->requestRebuild();
}

bool AudioTrackContainer::anyChannelSolo() const
{
    for (auto track : audioTracks) {
        for (auto channel : track->audioChannelContainer->objects) {
            if (channel->getSolo())
                return true;
        }
    }
    return false;
}

std::pair<juce::Colour, int> AudioTrackContainer::nextAudioTrackColour(int ahead, const std::vector<juce::Colour>& taken) const
{
    // the next of the rotation, and the one after it for every track that
    // has the colour come to
    auto steps = 0;
    auto newColour = audium::WaveFormColours::peekWaveFormColour(ahead + steps++);

    for (auto track : audioTracks) {
        if(newColour == track->getViewState().getColour())
            newColour = audium::WaveFormColours::peekWaveFormColour(ahead + steps++);
    }
    for (const auto& colour : taken) {
        if(newColour == colour)
            newColour = audium::WaveFormColours::peekWaveFormColour(ahead + steps++);
    }

    return { newColour, steps };
}

juce::Colour AudioTrackContainer::getNewAudioTrackColour() const
{
    const auto [newColour, steps] = nextAudioTrackColour();

    // taken: the rotation moves on by what was looked at
    for (auto step = 0; step < steps; ++step)
        audium::WaveFormColours::getNewWaveFormColour();

    return newColour;
}

std::vector<juce::Colour> AudioTrackContainer::peekNewAudioTrackColours(int count) const
{
    // each as the track before it had been made in its colour
    std::vector<juce::Colour> colours;
    auto ahead = 0;
    for (auto index = 0; index < count; ++index) {
        const auto [colour, steps] = nextAudioTrackColour(ahead, colours);
        colours.push_back(colour);
        ahead += steps;
    }
    return colours;
}

bool AudioTrackContainer::copySelectedChannelsToNewTrack(bool copyChannels)
{
    std::vector<std::shared_ptr<AudioChannel>> audioChannels;
    for (auto object : getSelectionManager()->getSelectedObjects())
        if (auto audioChannel = std::dynamic_pointer_cast<AudioChannel>(object))
            audioChannels.push_back(audioChannel);

    return transferChannels(audioChannels, [this]
    {
        auto audioTrack = createNewAudioTrack(juce::String());
        audioTrack->getViewState().setColour(getNewAudioTrackColour());
        return audioTrack;
    },
    std::nullopt, copyChannels, "copy channel(s)").wasOk();
}

juce::Result AudioTrackContainer::moveChannelsToTrack(const std::vector<std::shared_ptr<AudioChannel>>& audioChannels,
                                                      std::shared_ptr<AudioTrack> targetTrack,
                                                      int insertIndex,
                                                      bool copyChannels)
{
    if (targetTrack == nullptr)
        return juce::Result::fail("There is no track to move the channels to.");

    // the ones of other tracks, each once, in the order they have in the project
    std::vector<std::shared_ptr<AudioChannel>> channelsToMove;
    for (const auto& audioChannel : audioChannels) {
        if (audioChannel == nullptr || &audioChannel->getAudioTrack() == targetTrack.get())
            continue;
        if (std::find(channelsToMove.begin(), channelsToMove.end(), audioChannel) == channelsToMove.end())
            channelsToMove.push_back(audioChannel);
    }
    std::stable_sort(channelsToMove.begin(), channelsToMove.end(), [] (const auto& first, const auto& second)
    {
        return std::pair(first->getAudioTrack().getId(), first->getChannelNumber())
             < std::pair(second->getAudioTrack().getId(), second->getChannelNumber());
    });

    return transferChannels(channelsToMove, [targetTrack] { return targetTrack; },
                            insertIndex, copyChannels,
                            copyChannels ? "copy channel(s)" : "move channel(s)");
}

juce::Result AudioTrackContainer::transferChannels(const std::vector<std::shared_ptr<AudioChannel>>& audioChannels,
                                                   const std::function<std::shared_ptr<AudioTrack>()>& makeTargetTrack,
                                                   std::optional<int> insertIndex,
                                                   bool copyChannels,
                                                   const juce::String& transactionName)
{
    const juce::String what = audioChannels.size() == 1 ? "The channel" : "The channels";
    const juce::String how = copyChannels ? "copied" : "moved";

    if (audioChannels.empty())
        return juce::Result::fail("There is no channel to be " + how + ".");

    // a copy adds channels to the project, a move does not
    const auto numProjectChannels = getNumAudioTrackChannels();
    const auto numChannelsLeft = juce::jmax(0, MAX_AUDIO_CHANNELS - numProjectChannels);
    if (copyChannels && static_cast<int>(audioChannels.size()) > numChannelsLeft)
        return juce::Result::fail(what + " cannot be copied: the project has " + juce::String(numProjectChannels)
                                  + " of at most " + juce::String(MAX_AUDIO_CHANNELS) + " audio channels.");

    auto filesOnChannel = [] (const AudioTrack& track, int channelNumber)
    {
        std::vector<std::shared_ptr<AudioResource>> files;
        for (auto resource : track.getAudioResources())
            if (resource->getChannelMapping().getDestinationChannel() == channelNumber)
                files.push_back(resource);
        return files;
    };

    // The other track opens the channels' files anew. One it cannot open -
    // gone from the disk, or still being recorded - would be lost to the
    // project with its channel, so nothing is touched then: the tracks could
    // not even be put back as they were, that reads the files as well.
    for (const auto& audioChannel : audioChannels) {
        for (const auto& resource : filesOnChannel(audioChannel->getAudioTrack(), audioChannel->getChannelNumber())) {
            const auto fileName = resource->getLocalFile().getFileName();
            if (resource->isRecording())
                return juce::Result::fail(what + " cannot be " + how + " while " + fileName + " is being recorded.");
            if (resource->isMissing() || !resource->getLocalFile().existsAsFile())
                return juce::Result::fail(what + " cannot be " + how + ": the file " + fileName + " is missing.");
        }
    }

    auto action = std::make_unique<UndoableContainerAction>(*this);

    auto arrived = true;
    try {
        auto targetTrack = makeTargetTrack();
        const auto insertAt = insertIndex.has_value()
                                  ? std::optional<int>(juce::jlimit(0, targetTrack->getNumAudioTrackChannels(), *insertIndex))
                                  : std::nullopt;
        auto numArrived = 0;
        // the groups the channels' groups have got on the track so far
        AudioTrack::TransferredGroups transferredGroups;

        for (const auto& audioChannel : audioChannels) {
            auto& sourceTrack = audioChannel->getAudioTrack();
            const auto numFiles = filesOnChannel(sourceTrack, audioChannel->getChannelNumber()).size();

            json j;
            sourceTrack.writeChannelToJson(j, audioChannel.get());
            const auto sourceGroups = sourceTrack.getResourceGroups();

            // A channel leaves its track only once all its files have
            // arrived - unless the project is full: then the other track
            // has no channel for it before it has left its own.
            const auto leavesFirst = !copyChannels && getNumAudioTrackChannels() >= MAX_AUDIO_CHANNELS;
            if (leavesFirst)
                sourceTrack.deleteChannel(audioChannel.get());

            targetTrack->mergeChannelFromJson(j, sourceGroups, transferredGroups);

            // it came in as the last channel
            const auto arrivedAt = targetTrack->getNumAudioTrackChannels() - 1;
            if (filesOnChannel(*targetTrack, arrivedAt).size() != numFiles) {
                arrived = false;
                break;
            }

            if (!copyChannels && !leavesFirst)
                sourceTrack.deleteChannel(audioChannel.get());
            if (insertAt.has_value())
                targetTrack->moveChannel(arrivedAt, *insertAt + numArrived);
            ++numArrived;
        }
    }
    catch (std::exception& e) {
        std::cout << "AudioTrackContainer::transferChannels -> " << e.what() << std::endl;
        arrived = false;
    }

    if (!arrived) {
        // back to how it was: the channels may have got partway
        action->undo();
        return juce::Result::fail(what + " could not be " + how + ".");
    }

    action->storeNewState();
    const auto applied = getUndoManager()->perform(action.release(), transactionName);
    getUndoManager()->beginNewTransaction();
    return applied ? juce::Result::ok() : juce::Result::fail(what + " could not be " + how + ".");
}

juce::Result AudioTrackContainer::relocateAudioFile(const juce::File& currentFile,
                                                    const juce::File& newFile,
                                                    const std::vector<juce::File>& furtherFiles)
{
    auto resourcesPlaying = [this] (const juce::File& file)
    {
        std::vector<std::shared_ptr<AudioResource>> resources;
        for (const auto& track : audioTracks)
            for (const auto& resource : track->getAudioResources())
                if (resource->getLocalFile() == file)
                    resources.push_back(resource);
        return resources;
    };

    if (currentFile == juce::File() || resourcesPlaying(currentFile).empty())
        return juce::Result::fail(currentFile.getFileName() + " is not used in the project.");

    if (! newFile.existsAsFile())
        return juce::Result::fail(newFile.getFileName() + " does not exist.");

    // Whether `to` can stand in for `from`, with the reason for the user when
    // it cannot: not audio, fewer channels than the project plays of the file,
    // or so short that a region would lie wholly past its end.
    auto canStandIn = [&] (const juce::File& from, const juce::File& to) -> juce::Result
    {
        std::unique_ptr<juce::AudioFormatReader> reader(audioResourceContainer->getAudioFormatManager()->createReaderFor(to));
        if (reader == nullptr || reader->sampleRate <= 0.0)
            return juce::Result::fail(to.getFileName() + " cannot be read as audio.");

        const auto resources = resourcesPlaying(from);

        auto channelsNeeded = 0;
        for (const auto& resource : resources)
            channelsNeeded = std::max(channelsNeeded, resource->getChannelMapping().getSourceChannel() + 1);

        const auto numChannels = static_cast<int>(reader->numChannels);
        if (numChannels < channelsNeeded)
            return juce::Result::fail(to.getFileName() + " has " + juce::String(numChannels)
                                      + (numChannels == 1 ? " channel" : " channels") + ", the project uses "
                                      + juce::String(channelsNeeded) + " of " + from.getFileName() + ".");

        const auto newLength = static_cast<double>(reader->lengthInSamples) / reader->sampleRate;
        for (const auto& resource : resources) {
            const auto resourceGroup = resource->getResourceGroup();

            // the group is as long as its longest file
            auto lengthAfter = newLength;
            for (const auto& other : resourceGroup->getAudioResources())
                if (other->getLocalFile() != from)
                    lengthAfter = std::max(lengthAfter, other->getFileLength(audium::seconds));

            for (const auto& region : resourceGroup->getAudioRegionContainer()->getObjects())
                if (region->getRegionData(audium::seconds).getStart() >= lengthAfter)
                    return juce::Result::fail(to.getFileName() + " is too short: the region " + region->getName()
                                              + " starts after its end.");
        }
        return juce::Result::ok();
    };

    const auto standsIn = canStandIn(currentFile, newFile);
    if (standsIn.failed())
        return standsIn;

    struct Relocation
    {
        juce::File from, to;
    };
    std::vector<Relocation> relocations { { currentFile, newFile } };

    const auto missingFiles = audioResourceContainer->getMissingAudioFiles();
    const auto wasMissing = std::find(missingFiles.begin(), missingFiles.end(), currentFile) != missingFiles.end();

    // The other missing files are located along with it, each under its own
    // name: from the files handed in, or - a folder moved as a whole - from
    // beside the file located.
    if (wasMissing) {
        for (const auto& missingFile : missingFiles) {
            if (missingFile == currentFile || missingFile == juce::File())
                continue;

            auto candidate = newFile.getSiblingFile(missingFile.getFileName());
            for (const auto& furtherFile : furtherFiles)
                if (furtherFile != newFile && furtherFile.getFileName() == missingFile.getFileName())
                    candidate = furtherFile;

            if (candidate.existsAsFile() && canStandIn(missingFile, candidate).wasOk())
                relocations.push_back({ missingFile, candidate });
        }
    }

    // The resources are pointed at their new files, and the undo step applies
    // that state by reading the project once: voices, thumbnails and analysis
    // come from the one path that opens a project.
    auto relocate = [&]
    {
        struct Opened
        {
            juce::File from;
            juce::URL url;
            std::shared_ptr<juce::AudioFormatReader> reader;
        };
        std::vector<Opened> opened;

        const auto audioDirectory = audioResourceContainer->getCurrentAudioFileDirectory();
        const auto filesBefore = audioDirectory.findChildFiles(juce::File::findFiles, false);
        std::vector<juce::File> filesInProject;

        // a failure takes the copies it made out of the project again: they
        // belong to nothing, and would only be found as redundant files later
        auto failed = [&]
        {
            // the readers hold the files open
            opened.clear();
            for (const auto& file : filesInProject)
                if (file.isAChildOf(audioDirectory) && ! filesBefore.contains(file))
                    file.deleteFile();
            return false;
        };

        // every file is copied and opened before a resource is touched, so a
        // failure leaves the project as it was
        for (const auto& relocation : relocations) {
            // url is changed if the audio file was copied to our Media/Audio directory
            auto url = juce::URL(relocation.to);
            audioResourceContainer->copyToAudioFileDirectoryIfNeeded(url);
            filesInProject.push_back(url.getLocalFile());

            if (! url.getLocalFile().existsAsFile() || ! url.getLocalFile().isAChildOf(audioDirectory))
                return failed();

            auto reader = audioResourceContainer->getAudioFormatReaderForUrl(url);
            if (reader == nullptr)
                return failed();

            opened.push_back({ relocation.from, url, reader });
        }

        std::vector<std::shared_ptr<ResourceGroup>> relocatedGroups;
        for (const auto& file : opened) {
            for (const auto& resource : resourcesPlaying(file.from)) {
                resource->relocate(file.url, file.reader);

                const auto resourceGroup = resource->getResourceGroup();
                if (std::find(relocatedGroups.begin(), relocatedGroups.end(), resourceGroup) == relocatedGroups.end())
                    relocatedGroups.push_back(resourceGroup);
            }
        }

        // a shorter file: a region reaching past its end is cut back to it,
        // and starts where it started
        for (const auto& resourceGroup : relocatedGroups) {
            const auto length = resourceGroup->getMaxLength(audium::seconds);
            for (const auto& region : resourceGroup->getAudioRegionContainer()->getObjects()) {
                auto range = region->getRegionData(audium::seconds);
                if (range.getEnd() > length) {
                    range.setEnd(std::max(range.getStart(), length));
                    region->setRegionData(range, audium::seconds);
                }
            }
        }
        return true;
    };

    if (! applyAsUndoableEdit(*this, relocate, wasMissing ? "Locate Audio File" : "Replace Audio File"))
        return juce::Result::fail(currentFile.getFileName() + " could not be replaced by " + newFile.getFileName() + ".");

    return juce::Result::ok();
}

bool AudioTrackContainer::addAudioFiles(const juce::StringArray& filenames,
                                        double position,
                                        std::function<void (std::string)> callback,
                                        bool undo)
{
    auto addFiles = [&]
    {
        auto audioTrack = createNewAudioTrack(juce::String());
        audioTrack->getViewState().setColour(getNewAudioTrackColour());
        if (!audioTrack->addAudioFiles(filenames, position, callback, false)) {
            deleteAudioTrack(audioTrack.get());
            return false;
        }
        return true;
    };

    // Undo: snapshot before the new track exists, or undo leaves it behind empty
    return undo ? applyAsUndoableEdit(*this, addFiles, "File(s) added") : addFiles();
}

int AudioTrackContainer::importAudioFiles(const juce::StringArray& filenames,
                                          double position,
                                          ImportPlacement placement,
                                          std::function<void (std::string)> callback,
                                          std::shared_ptr<AudioTrack> targetTrack,
                                          bool undo)
{
    if (filenames.isEmpty())
        return 0;

    juce::StringArray failed;
    auto collectError = [&failed] (std::string error) { failed.add(error); };

    // into an existing track, or into a new one that goes again if nothing landed on it
    auto newTrack = [this]
    {
        auto audioTrack = createNewAudioTrack(juce::String());
        audioTrack->getViewState().setColour(getNewAudioTrackColour());
        return audioTrack;
    };
    auto trackForFiles = [&targetTrack, &newTrack]
    {
        return targetTrack != nullptr ? targetTrack : newTrack();
    };
    auto removeIfEmpty = [this, &targetTrack] (std::shared_ptr<AudioTrack>& audioTrack, int importedOnIt)
    {
        if (importedOnIt == 0 && audioTrack != targetTrack)
            deleteAudioTrack(audioTrack.get());
    };

    auto imported = 0;

    auto import = [&]
    {
        if (placement == ImportPlacement::backToBack) {
            auto audioTrack = trackForFiles();
            auto playList = audioTrack->getPlayListContainer();
            auto clipStart = position;
            for (auto& filename : filenames) {
                // The first file joins a clip it is put on, as a single file
                // does. The ones behind it are clips of their own wherever
                // they come to lie, also over a clip that is there already.
                const auto clipsBefore = playList->getPlayListItems();
                if (audioTrack->addAudioFiles({filename}, clipStart, collectError, false, imported == 0)) {
                    ++imported;

                    // the next file starts where this one's clip ends: the
                    // new clip, or the one it joined
                    PlayListItem* clip = nullptr;
                    for (auto& item : playList->getPlayListItems())
                        if (std::find(clipsBefore.begin(), clipsBefore.end(), item) == clipsBefore.end())
                            clip = &*item;
                    if (clip == nullptr)
                        clip = playList->itemAtAbsolutePosition(clipStart, audium::clocks);
                    if (clip != nullptr)
                        clipStart = clip->getAbsolutePositionRange(audium::clocks).getEnd();
                }
            }
            removeIfEmpty(audioTrack, imported);
        }
        else if (placement == ImportPlacement::stackedChannels) {
            // one file at a time, so a failing file is reported on its own: the
            // first one creates the clip, the others land on it as extra channels
            auto audioTrack = trackForFiles();
            for (auto& filename : filenames) {
                if (audioTrack->addAudioFiles({filename}, position, collectError, false))
                    ++imported;
            }
            removeIfEmpty(audioTrack, imported);
        }
        else {
            // A target track takes the first file that lands, as it takes
            // a single one, and each track below it the next one. Where
            // the tracks end, every file gets a new track of its own.
            std::vector<std::shared_ptr<AudioTrack>> tracksFromTarget;
            if (targetTrack != nullptr) {
                tracksFromTarget.assign(std::find(audioTracks.begin(), audioTracks.end(), targetTrack), audioTracks.end());
                if (tracksFromTarget.empty())
                    tracksFromTarget.push_back(targetTrack);
            }

            size_t next = 0;
            for (auto& filename : filenames) {
                const auto isNew = next >= tracksFromTarget.size();
                auto audioTrack = isNew ? newTrack() : tracksFromTarget[next];
                auto added = audioTrack->addAudioFiles({filename}, position, collectError, false) ? 1 : 0;
                imported += added;

                if (isNew && added == 0)
                    deleteAudioTrack(audioTrack.get());
                else if (! isNew && added > 0)
                    ++next;   // a file that fails leaves the track to the next one
            }
        }
        return imported > 0;
    };

    if (undo)
        applyAsUndoableEdit(*this, import, "Import audio");
    else
        import();

    if (!failed.isEmpty())
        NullCheckedInvocation::invoke(callback, failed.joinIntoString("\n").toStdString());

    return imported;
}

} // namespace audium

