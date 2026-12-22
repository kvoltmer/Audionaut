//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Engine/Recording/Recording.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Resource/AudioResource.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListItem.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/Factory/AudioTrackFactory.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/AudioSources/VoiceSource.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/Analysis/AnalysisProvider.h"
#include "Engine/Undo/UndoableChannelAction.h"
#include "Engine/Undo/UndoableEdit.h"
#include "Engine/Effects/MixerPlanner.h"

#include <map>
#include <numeric>
#include <optional>

namespace audium {

namespace {

/// Whether the clips of `resourceGroup` on `track` lie where the written
/// clips `jsonClips` do, one for one. Then, for each of `jsonClips`, the clip
/// at its place. Length, fades, speed and stretch may differ: the clips of
/// the track keep theirs. Groups without a clip are not the same.
std::optional<std::vector<std::shared_ptr<PlayListItem>>> clipsAtSamePlaces (AudioTrack& track,
                                                                            const std::shared_ptr<ResourceGroup>& resourceGroup,
                                                                            const std::vector<json*>& jsonClips)
{
    if (jsonClips.empty())
        return std::nullopt;

    std::vector<std::shared_ptr<PlayListItem>> clips;
    for (const auto& item : track.getPlayListContainer()->getPlayListItems())
        if (item->getRegion() != nullptr && item->getRegion()->getResourceGroup() == resourceGroup)
            clips.push_back(item);
    if (clips.size() != jsonClips.size())
        return std::nullopt;

    std::vector<std::shared_ptr<PlayListItem>> clipsAtPlaces;
    for (auto* jsonClip : jsonClips) {
        if (!jsonClip->contains("position_clocks"))
            return std::nullopt;
        const auto position = (*jsonClip)["position_clocks"].get<double>();

        // each clip of the group for one of the written ones
        auto clipThere = std::find_if(clips.begin(), clips.end(), [position] (const auto& clip)
        {
            return clip != nullptr && clip->getAbsolutePosition(audium::clocks) == position;
        });
        if (clipThere == clips.end())
            return std::nullopt;

        clipsAtPlaces.push_back(*clipThere);
        clipThere->reset();
    }
    return clipsAtPlaces;
}

// The track's resource groups; projects from before the rename call them "sub_groups".
json resourceGroupsFromJson(const json& input)
{
    if (input.contains("resource_groups"))
        return input["resource_groups"];
    if (input.contains("sub_groups"))
        return input["sub_groups"]; // legacy support
    return json();
}

} // namespace

// Out of line: the pending undo step is only forward-declared in the header.
AudioTrack::AudioTrack(AudioTrackContainer &owner_,
                       AudioResourceContainer &audioResourceContainer_,
                       std::shared_ptr<VoiceSourceContainer> voiceSourceContainer_,
                       std::shared_ptr<SelectionManager> selectionManager_,
                       std::shared_ptr<tResourceGroupContainer> resourceGroups_,
                       std::shared_ptr<tAudioChannelContainer> channels_,
                       std::shared_ptr<AnalysisProvider> analysisProvider_,
                       juce::String nameString_) :
    Selectable(selectionManager_),
    owner(owner_),
    audioResourceContainer(audioResourceContainer_),
    voiceSourceContainer(voiceSourceContainer_),
    selectionManager(selectionManager_),
    analysisProvider(analysisProvider_),
    resourceGroupContainer(resourceGroups_),
    audioChannelContainer(channels_),
    name(nameString_.toStdString()),
    trackInserts(owner_.getMixerPlanner())
{
    playListContainer = std::shared_ptr<PlayListContainer> (new PlayListContainer(*this,
                                                                                  owner.getTempoProvider(),
                                                                                  voiceSourceContainer,
                                                                                  selectionManager));
}

AudioTrack::~AudioTrack()
{
    // cleanup() has already run on every path that drops a track
    // (deleteAudioTrack, AudioTrackContainer::cleanup, the selectable
    // containers). A track can still be destroyed after the engine that owned
    // it - a shared_ptr held by a component or a test - and then
    // audioResourceContainer is a dangling reference: never reach into it
    // from here (cleanup() and ResourceGroup::cleanup() both do). Regions and
    // resources hold a shared_ptr to the track, so none can exist once this
    // runs; only track-owned objects are left to drop.
    resourceGroupContainer->release();
    audioChannelContainer->release();
    playListContainer->playListItems.release();
}

void AudioTrack::cleanup()
{
    resourceGroupContainer->cleanup();
    audioChannelContainer->cleanup();
    owner.publishNumAudioTrackChannels();
    playListContainer->playListItems.cleanup();
    getAudioResourceContainer().removeAudioResourcesForTrack(this);
}

void AudioTrack::setAudioTrackName(const juce::String newName)
{
    name = newName.toStdString();
}

std::vector<std::shared_ptr<AudioResource>> AudioTrack::getAudioResources() const
{
    return audioResourceContainer.getAudioResourcesForTrack(const_cast<AudioTrack*>(this));
}

const int AudioTrack::getId() const
{
    return owner.getAudioTrackId(std::dynamic_pointer_cast<const AudioTrack>(getSharedPtr()));
}

const int AudioTrack::getChannelOffset() const
{
    return owner.getChannelOffset(std::dynamic_pointer_cast<const AudioTrack>(getSharedPtr()));
}

bool AudioTrack::writeToJson (json& output)
{
    output["name"] = name;
    viewState.writeToJson(output);
    trackInserts.writeToJson(output);

    return writeChannelToJson(output, nullptr);
}

bool AudioTrack::writeChannelToJson (json& output, AudioChannel* audioChannel)
{
    for (auto channel : audioChannelContainer->getObjects()) {
        if (audioChannel == nullptr || channel.get() == audioChannel) {
            json element = channel->data;
            channel->sends.writeToJson(element);
            output["channels"] += element;
        }
    }
    
    for (auto resourceGroup : resourceGroupContainer->getObjects()) {
        json j;
        resourceGroup->writeChannelToJson(j, audioChannel);
        output["resource_groups"] += j;
    }

    playListContainer->writeChannelToJson(output, audioChannel);


    return true;
}

void AudioTrack::mergeChannelFromJson(json& input,
                                      const std::vector<std::shared_ptr<ResourceGroup>>& sourceGroups,
                                      TransferredGroups& transferred)
{
    // merge channels
    auto jsonChannels = input["channels"];
    
    auto destChannel = -1;
    for (auto& jsonElement : jsonChannels) {
        auto channel = addChannel();
        destChannel = channel->getChannelNumber();
        channel->data = jsonElement;
        // a track input names a track of the project the channel comes
        // from, by its position there: it does not carry over
        channel->data.inputTrack = -1;
        channel->data.inputTrackChannel = 0;
        channel->commitChannelData();
        channel->sends.readFromJson(jsonElement);
    }
    jassert(destChannel != -1);
    
    // merge resource groups
    jassert(input.contains("resource_groups") || input.contains("sub_groups"));
    auto jsonResourceGroups = resourceGroupsFromJson(input);

    // Regions and clips name their resource group by its index in the track
    // they come from. This track may have groups of its own, so each index
    // is turned into the one the group has here.
    std::map<int, int> groupIds;
    auto sourceGroupId = -1;

    // the clips of the channel's track, by the group they play
    std::map<int, std::vector<json*>> jsonClipsOfGroup;
    if (input.contains("play_list_vector"))
        for (auto& jsonClip : input["play_list_vector"])
            jsonClipsOfGroup[jsonClip.value("resource_group_id", 0)].push_back(&jsonClip);

    for (auto& jsonResourceGroup : jsonResourceGroups) {
        ++sourceGroupId;

        // a group without a file on the channel has nothing to bring along
        if (!jsonResourceGroup.contains("resources"))
            continue;

        const auto sourceGroup = static_cast<std::size_t>(sourceGroupId) < sourceGroups.size()
                                     ? sourceGroups[static_cast<std::size_t>(sourceGroupId)]
                                     : nullptr;
        jassert(sourceGroup != nullptr);

        const auto& jsonClips = jsonClipsOfGroup[sourceGroupId];

        // The group an earlier channel of the same group went to, so the
        // channels of one clip are one clip again.
        std::shared_ptr<ResourceGroup> resourceGroup;
        if (auto known = transferred.find(sourceGroup); sourceGroup != nullptr && known != transferred.end())
            resourceGroup = known->second;

        // Or a group of this track whose clips lie where the channel's
        // clips do: the channel becomes a part of them. Two groups of one
        // track stay two groups here, so none of the ones its other groups
        // went to.
        std::optional<std::vector<std::shared_ptr<PlayListItem>>> clipsToJoin;
        if (resourceGroup != nullptr) {
            clipsToJoin = clipsAtSamePlaces(*this, resourceGroup, jsonClips);
        }
        else {
            for (auto candidate : getResourceGroups()) {
                const auto takenByTheTrack = std::any_of(transferred.begin(), transferred.end(), [&] (const auto& entry)
                {
                    return entry.second == candidate
                        && (sourceGroup == nullptr || &entry.first->getAudioTrack() == &sourceGroup->getAudioTrack());
                });
                if (takenByTheTrack)
                    continue;

                clipsToJoin = clipsAtSamePlaces(*this, candidate, jsonClips);
                if (clipsToJoin.has_value()) {
                    resourceGroup = candidate;
                    break;
                }
            }
        }

        if (resourceGroup == nullptr)
            resourceGroup = createNewResourceGroup();
        if (sourceGroup != nullptr)
            transferred[sourceGroup] = resourceGroup;

        // A clip joined stays as it is on this track - its region, fades,
        // speed and stretch - and only gets the channel's gain: the written
        // clip becomes that clip, and its own region is not needed here.
        std::vector<int> regionsOfClipsJoined;
        if (clipsToJoin.has_value()) {
            for (std::size_t i = 0; i < jsonClips.size(); ++i) {
                auto& jsonClip = *jsonClips[i];
                regionsOfClipsJoined.push_back(jsonClip.value("region_id", -1));

                json jsonClipHere;
                (*clipsToJoin)[i]->writeToJson(jsonClipHere);
                jsonClipHere.erase("gain_vector");
                if (jsonClip.contains("channel_clip_gain"))
                    jsonClipHere["channel_clip_gain"] = jsonClip["channel_clip_gain"];
                jsonClipHere["selected"] = false;
                // still the group of its own track: turned into this track's below
                jsonClipHere["resource_group_id"] = sourceGroupId;
                jsonClip = jsonClipHere;
            }
        }

        const auto groupId = resourceGroup->getId();
        groupIds[sourceGroupId] = groupId;
        if (jsonResourceGroup.contains("regions")) {
            // A region the group has here already - by its range: the name
            // is the other file's in a group joined - is not made again.
            auto jsonRegions = json::array();
            auto regionContainer = resourceGroup->getAudioRegionContainer();
            auto regionId = -1;
            for (auto& jsonRegion : jsonResourceGroup["regions"]) {
                ++regionId;
                if (std::find(regionsOfClipsJoined.begin(), regionsOfClipsJoined.end(), regionId) != regionsOfClipsJoined.end())
                    continue;

                const AudioRegionData regionData = jsonRegion;
                auto known = false;
                for (auto i = 0; i < regionContainer->getNumRegions() && !known; ++i)
                    known = regionContainer->getRegion(i)->getRegionData(audium::seconds) == regionData.range;
                if (known)
                    continue;

                jsonRegion.erase("sub_group_id"); // legacy
                jsonRegion["resource_group_id"] = groupId;
                jsonRegions.push_back(jsonRegion);
            }
            jsonResourceGroup["regions"] = jsonRegions;
        }

        resourceGroup->mergeFromJson(jsonResourceGroup, destChannel);
    }

    // merge playlist: the clips of the groups that came along
    auto jsonClips = json::array();
    if (input.contains("play_list_vector")) {
        for (auto& jsonClip : input["play_list_vector"]) {
            const auto clipGroupId = jsonClip.value("resource_group_id", 0);
            auto groupId = groupIds.find(clipGroupId);
            if (groupId == groupIds.end()) {
                // A clip without a file on the channel stays behind: there
                // is nothing of it to show or play here. A clip of a group
                // its track does not have is another matter.
                if (clipGroupId < 0 || clipGroupId > sourceGroupId) {
                    jassertfalse;
                    std::cout << "AudioTrack::mergeChannelFromJson -> clip of unknown resource group " << clipGroupId << std::endl;
                }
                continue;
            }
            jsonClip["resource_group_id"] = groupId->second;
            jsonClips.push_back(jsonClip);
        }
    }
    input["play_list_vector"] = jsonClips;
    getPlayListContainer()->mergeFromJson(input, destChannel);
}

bool AudioTrack::readFromJson (json& input, bool rebuild)
{
    lastReadRebuiltChannels = false;

    json output;
    writeToJson(output);
    if (input == output)
    {
        return true;
    }


    if (rebuild)
        cleanup();
    
    if (input.contains("name"))
        name = input["name"].template get<std::string>();

    viewState.readFromJson(input);
    trackInserts.readFromJson(input);

    // Channels
    auto jsonChannels = input["channels"];
    
    // Each section decides for itself whether it can be read in place.
    // Escalating the shared flag here would skip the resource-group cleanup
    // below and push new groups on top of the existing ones.
    auto rebuildChannels = rebuild;
    if (!rebuildChannels && jsonChannels.size() != audioChannelContainer->size()) {
        rebuildChannels = true;
        audioChannelContainer->cleanup();
    }
    lastReadRebuiltChannels = rebuildChannels;
    auto c = 0;
    for (auto& jsonElement : jsonChannels) {
        std::shared_ptr<AudioChannel> channel = nullptr;
        if (rebuildChannels) {
            channel = addChannel();
        }
        else {
            channel = audioChannelContainer->getObjects()[c];
        }
        if (channel != nullptr) {
            const auto previousInputTrack = channel->data.inputTrack;
            const auto previousInputTrackChannel = channel->data.inputTrackChannel;
            channel->data = jsonElement;
            channel->commitChannelData();
            channel->sends.readFromJson(jsonElement);

            // which track feeds which is the plan's to follow (undo and redo come through here)
            if (channel->data.inputTrack != previousInputTrack || channel->data.inputTrackChannel != previousInputTrackChannel)
                if (auto* planner = owner.getMixerPlanner())
                    planner->requestRebuild();
        }
        c++;
    }
    
    // ResourceGroups
    auto jsonResourceGroups = resourceGroupsFromJson(input);
    
    auto rebuildGroups = rebuild;
    if (!rebuildGroups && jsonResourceGroups.size() != resourceGroupContainer->size()) {
        rebuildGroups = true;
        resourceGroupContainer->cleanup();
    }
    auto i = 0;
    for (auto& jsonElement : jsonResourceGroups)
    {
        std::shared_ptr<ResourceGroup> resourceGroup = nullptr;
        if (rebuildGroups)
        {
            resourceGroup = AudioTrackFactory::createResourceGroup(*this);
            resourceGroupContainer->push_back(resourceGroup);
        }
        else
        {
            resourceGroup = resourceGroupContainer->getObjects()[i];
        }
        
        if (resourceGroup != nullptr)
            if (!resourceGroup->readFromJson(jsonElement, rebuildGroups))
                return false;
        
        i++;
    }
    
    // PlayList
    return playListContainer->readFromJson(input, rebuild);
}

int AudioTrack::getNumAudioTrackChannels() const
{
    return static_cast<int>(audioChannelContainer->getObjects().size());
}

void AudioTrack::ensureNumChannels(int channelsNeeded)
{
    MixerPlanner::ScopedBatch planBatch (owner.getMixerPlanner());
    while (getNumAudioTrackChannels() < channelsNeeded)
    {
        if (addChannel() == nullptr)
            break;
    }
}

std::shared_ptr<AudioChannel> AudioTrack::addChannel()
{
    if (getAudioTrackContainer().getNumAudioTrackChannels() < MAX_AUDIO_CHANNELS) {
        // the plan follows once the layout below is committed
        MixerPlanner::ScopedBatch planBatch (owner.getMixerPlanner());
        auto channel = std::make_shared<AudioChannel>(*this,
                                                      selectionManager,
                                                      getAudioTrackContainer().audioBusInterface);
        audioChannelContainer->push_back(channel);
        owner.publishNumAudioTrackChannels();

        // The new channel's bus channel gets its state (and channel number,
        // which input monitoring and recording go by) right away; on an
        // earlier track it also moves every later track up the bus.
        const auto id = getId();
        if (id >= 0 && id + 1 < owner.getNumItems())
            owner.commitChannelLayout(static_cast<std::size_t>(id), owner.getNumAudioTrackChannels());
        else if (id >= 0)
            channel->commitChannelData();

        return channel;
    }
    std::cout << "error: max audio channels reached: " << getAudioTrackContainer().getNumAudioTrackChannels() << std::endl;
    return nullptr;
}

std::shared_ptr<AudioChannel> AudioTrack::getChannel(int channelNumber) const
{
    if ((std::size_t)channelNumber < audioChannelContainer->getObjects().size())
    {
        jassert(audioChannelContainer->getObject((std::size_t)channelNumber)->getChannelNumber() == channelNumber);
        return audioChannelContainer->getObject((std::size_t)channelNumber);
    }
    return nullptr;
}

void AudioTrack::setGain(float gain, int channelNumber) {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        channel->setGain(gain);
    }
}

float AudioTrack::getGain(int channelNumber) const {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        return channel->getGain();
    }
    return 0.0;
}

void AudioTrack::setPan(float pan, int channelNumber) {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        channel->setPan(pan);
    }
}

float AudioTrack::getPan(int channelNumber) const {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        return channel->getPan();
    }
    return 0.0;
}

void AudioTrack::setMute(bool bMute, int channelNumber) {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        channel->setMute(bMute);
    }
}

bool AudioTrack::getMute(int channelNumber) const {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        return channel->getMute();
    }
    return 0.0;
}

void AudioTrack::setSolo(bool bSolo, int channelNumber) {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        channel->setSolo(bSolo);
    }
}

bool AudioTrack::getSolo(int channelNumber) const {
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        return channel->getSolo();
    }
    return 0.0;
}

void AudioTrack::setChannelData(const int channelNumber, const AudioChannelData data)
{
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        channel->data = data;
        channel->commitChannelData();
    }
}

const AudioChannelData AudioTrack::getChannelData(const int channelNumber) const
{
    if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
        return channel->data;
    }
    return AudioChannelData();
}

void AudioTrack::setRecordEnabled(const int channelNumber, bool bEnabled)
{
    if (channelNumber >= 0) {
        if (auto channel = audioChannelContainer->getObject((std::size_t)channelNumber)) {
            channel->setRecordEnabled(bEnabled);
        }
    }
    else {
        // all channels
        for (auto channel : audioChannelContainer->objects) {
            channel->setRecordEnabled(bEnabled);
        }
    }
}

bool AudioTrack::isRecordEnabled(const int channelNumber)
{
    if (channelNumber >= 0 && channelNumber < (int)audioChannelContainer->objects.size()) {
        return audioChannelContainer->getObject((std::size_t)channelNumber)->isRecordEnabled();
    }
    else {
        for (auto chan : audioChannelContainer->objects) {
            if (chan->isRecordEnabled())
                return true;
        }
        
        return false;
    }
}

bool AudioTrack::isRecording(const int channelNumber) const
{
    if (channelNumber >= 0 && (std::size_t)channelNumber < audioChannelContainer->objects.size()) {
        return audioChannelContainer->getObject((std::size_t)channelNumber)->isRecording();
    }
    else {
        for (auto chan : audioChannelContainer->objects) {
            if (chan->isRecording())
                return true;
        }
        
        return false;
    }
}

void AudioTrack::onDragStart(int channelNumber)
{
    undoableChannelAction = std::make_unique<UndoableChannelAction>(getAudioTrackContainer(),
                                                                    getId(),
                                                                    channelNumber);
}

void AudioTrack::onDragEnd(const juce::String& transactionName)
{
    if (undoableChannelAction == nullptr)
        return;

    auto action = std::move(undoableChannelAction);
    action->storeNewState();

    // a click or drag that left the channel as it was is not an undo step
    if (action->isNoOp())
        return;

    auto undoManager = getAudioTrackContainer().getUndoManager();
    undoManager->perform(action.release(), transactionName);
    undoManager->beginNewTransaction();
}

std::shared_ptr<ResourceGroup> AudioTrack::createNewResourceGroup()
{
    auto resourceGroup = AudioTrackFactory::createResourceGroup(*this);
    resourceGroupContainer->push_back(resourceGroup);
    return resourceGroup;
}

std::shared_ptr<ResourceGroup> AudioTrack::createNewResourceGroup(const std::shared_ptr<ResourceGroup> otherResourceGroup)
{
    auto resourceGroup = findExistingResourceGroup(otherResourceGroup);
    
    if (resourceGroup == nullptr) {
        resourceGroup = AudioTrackFactory::createResourceGroup(*this);
        
        // clone all resources
        auto otherResources = otherResourceGroup->getAudioResources();
        for (auto resource : otherResources) {
            
            auto newResource = resourceGroup->addAudioResourceFromUrl(resource->getUrl());
            // a missing file is known by what the project stored of it
            if (newResource->isMissing())
                newResource->setStoredFileInfo(static_cast<int>(resource->getNumAudioFileChannels()),
                                               resource->getFileLength(audium::seconds));
            auto srcChannel = resource->getChannelMapping().getSourceChannel();
            auto dstChannel = resource->getChannelMapping().getDestinationChannel();
            newResource->getChannelMapping().setOutputChannelMapping(srcChannel, dstChannel);
        }
        
        resourceGroupContainer->push_back(resourceGroup);
    }
    
    return resourceGroup;
}

std::shared_ptr<ResourceGroup> AudioTrack::findExistingResourceGroup(const std::shared_ptr<ResourceGroup>& otherResourceGroup)
{
    json jsonResourceGroup;
    otherResourceGroup->writeToJson(jsonResourceGroup);

    // Two groups of this track can have the same regions - a channel moved
    // here beside a clip of the same file - so the files tell them apart.
    const auto otherResources = otherResourceGroup->getAudioResources();
    auto playsSameFiles = [&otherResources] (const ResourceGroup& candidate)
    {
        const auto resources = candidate.getAudioResources();
        if (resources.size() != otherResources.size())
            return false;
        for (std::size_t i = 0; i < resources.size(); ++i) {
            auto& mine = resources[i]->getChannelMapping();
            auto& theirs = otherResources[i]->getChannelMapping();
            if (resources[i]->getUrl() != otherResources[i]->getUrl()
                || mine.getSourceChannel() != theirs.getSourceChannel()
                || mine.getDestinationChannel() != theirs.getDestinationChannel())
                return false;
        }
        return true;
    };

    // iterate over resource groups and compare it's regions by name, start and end
    for (auto resourceGroup : resourceGroupContainer->getObjects()) {
        if (!playsSameFiles(*resourceGroup))
            continue;

        auto regionContainer = resourceGroup->getAudioRegionContainer();
        auto otherRegions = jsonResourceGroup["regions"];
        auto numRegions = static_cast<size_t>(regionContainer->getNumRegions());
        if (numRegions == otherRegions.size()) {
            
            bool success = true;
            // check name, start, end
            for (size_t i = 0; i < numRegions; ++i) {
                auto r = regionContainer->getRegion((int)i);
                if (r->getName().toStdString() != otherRegions[i].at("name").get<std::string>()) {
                    success = false;
                    break;
                }
                
                if (abs(otherRegions[i].at("start").get<double>() - r->getRegionData(audium::seconds).getStart()) > 0.0) {
                    success = false;
                    break;
                }

                if (abs(otherRegions[i].at("end").get<double>() - r->getRegionData(audium::seconds).getEnd()) > 0.0) {
                    success = false;
                    break;
                }
            }
            
            if (success) {
                return resourceGroup;
            }
        }
    }
    return nullptr;
}

std::shared_ptr<ResourceGroup> AudioTrack::getDefaultResourceGroup() const
{
    if (resourceGroupContainer->getObjects().size() > 0)
    {
        return resourceGroupContainer->getObjects()[0];
    }
    jassertfalse;
    return  nullptr;
}


void AudioTrack::setSelected(bool bSelected)
{    
    audium::Selectable::setSelected(bSelected);
}


std::list<std::shared_ptr<PositionableBase>> AudioTrack::getPositionableItems() const
{
    // returns all positionable items
    
    std::list<std::shared_ptr<PositionableBase>> result;
    
    auto playListItems = getPlayListContainer()->getPlayListItems();
    for (auto playListItem : playListItems)
        result.push_back(playListItem);
    
    result.sort( []( const std::shared_ptr<PositionableBase> a, const std::shared_ptr<PositionableBase> b ) {
        return a->getAbsolutePositionRange(audium::clocks).getEnd() < b->getAbsolutePositionRange(audium::clocks).getEnd();
    } );
    
    return result;
}

bool AudioTrack::deleteSelectedObject(std::shared_ptr<audium::Selectable> object, bool &rebuild)
{
    if (ResourceGroup* resourceGroup = dynamic_cast<ResourceGroup*>(object.get()))
    {
        rebuild = true;
        return resourceGroupContainer->deleteObject(resourceGroup);
    }
    else if (AudioChannel* audioChannel = dynamic_cast<AudioChannel*>(object.get()))
    {
        rebuild = true;
        return deleteChannel(audioChannel);
    }
    else if (AudioRegion* audioRegion = dynamic_cast<AudioRegion*>(object.get()))
    {
        rebuild = false;
        auto result = audioRegion->getResourceGroup()->getAudioRegionContainer()->deleteAudioRegion(audioRegion);
        deleteUnusedResourceGroups();
        return result;
    }
    else if (PlayListItem* playListItem = dynamic_cast<PlayListItem*>(object.get()))
    {
        rebuild = false;
        return playListContainer->deletePlayListItem(playListItem, false);
    }
    
    return false;
}


bool AudioTrack::deleteChannel(AudioChannel* channel) {
    
    bool result = false;
    
    if (audioChannelContainer->objectExists(channel)) {
        MixerPlanner::ScopedBatch planBatch (owner.getMixerPlanner());
        const auto channelNumber = channel->getChannelNumber();
        const auto previousNumChannels = owner.getNumAudioTrackChannels();
        audioResourceContainer.onDeleteChannel(this, channel);
        
        if (audioChannelContainer->deleteObject(channel)) {
            result = true;

            // the inputs other tracks take from this one: the removed
            // channel's are gone, the later channels' move down with them
            // (the sides of the stereo output are not channels: they stay)
            const auto trackId = getId();
            owner.remapTrackInputs([trackId, channelNumber] (int& sourceTrack, int& sourceChannel) {
                if (sourceTrack != trackId || sourceChannel < 0)
                    return true;
                if (sourceChannel == channelNumber)
                    return false;
                if (sourceChannel > channelNumber)
                    --sourceChannel;
                return true;
            });

            owner.publishNumAudioTrackChannels();

            // this track's later channels and every later track move down the bus
            if (const auto id = getId(); id >= 0)
                owner.commitChannelLayout(static_cast<std::size_t>(id), previousNumChannels);

            // mapping changes for resources
            for (auto resource : getAudioResources()) {
                resource->getChannelMapping().decrementDestinationChannel(channelNumber);
            }
            
            // gain vector changes for playlist items
            for (const auto &item : getPlayListContainer()->getPlayListItems()) {
                item->getDynamics().onDeleteChannel(channelNumber);
            }
            
            // cleanup subgroups
            deleteEmptyResourceGroups();
        }
    }
    
    return result;
}

void AudioTrack::moveChannel(int channelNumber, int insertIndex)
{
    const auto numChannels = getNumAudioTrackChannels();
    if (!juce::isPositiveAndBelow(channelNumber, numChannels) ||
        !juce::isPositiveAndBelow(insertIndex, numChannels + 1))
        return;

    // in front of itself or of the one behind it: it is there already
    if (insertIndex == channelNumber || insertIndex == channelNumber + 1)
        return;

    // for each channel in the new order, the number it had before
    std::vector<int> previousChannels(static_cast<std::size_t>(numChannels));
    std::iota(previousChannels.begin(), previousChannels.end(), 0);
    MoveItemBefore(previousChannels, static_cast<std::size_t>(channelNumber), static_cast<std::size_t>(insertIndex));

    MixerPlanner::ScopedBatch planBatch (owner.getMixerPlanner());
    MoveItemBefore(audioChannelContainer->objects, static_cast<std::size_t>(channelNumber), static_cast<std::size_t>(insertIndex));

    // the files follow their channel
    for (auto resource : getAudioResources()) {
        auto dst = resource->getChannelMapping().getDestinationChannel();
        auto it = std::find(previousChannels.begin(), previousChannels.end(), dst);
        if (it != previousChannels.end())
            resource->getChannelMapping().setDestinationChannel(static_cast<int>(std::distance(previousChannels.begin(), it)));
    }

    // and so do the clip gains
    for (const auto &item : getPlayListContainer()->getPlayListItems())
        item->getDynamics().onReorderChannels(previousChannels);

    // and so do the inputs other tracks take from them
    const auto trackId = getId();
    owner.remapTrackInputs([trackId, &previousChannels] (int& sourceTrack, int& sourceChannel) {
        if (sourceTrack != trackId || sourceChannel < 0)
            return true;
        const auto it = std::find(previousChannels.begin(), previousChannels.end(), sourceChannel);
        if (it == previousChannels.end())
            return false;
        sourceChannel = static_cast<int>(std::distance(previousChannels.begin(), it));
        return true;
    });

    // the bus channels of this track take over the state of the channels now on them
    owner.publishNumAudioTrackChannels();
    if (const auto id = getId(); id >= 0)
        owner.commitChannelLayout(static_cast<std::size_t>(id), owner.getNumAudioTrackChannels());
}

void AudioTrack::deleteEmptyResourceGroups()
{
    std::vector<std::shared_ptr<ResourceGroup>> resourceGroupsToDelete;
    for (auto resourceGroup : resourceGroupContainer->getObjects()) {
        if (resourceGroup->getAudioResources().size() == 0) {
            resourceGroupsToDelete.push_back(resourceGroup);
        }
    }
    
    for (auto item : resourceGroupsToDelete) {
        resourceGroupContainer->deleteObject(item.get());
    }
}

void AudioTrack::deleteUnusedResourceGroups()
{
    std::vector<std::shared_ptr<ResourceGroup>> resourceGroupsToDelete;
    for (auto resourceGroup : resourceGroupContainer->getObjects()) {
        if (resourceGroup->getAudioRegionContainer()->getNumRegions() == 0) {
            resourceGroupsToDelete.push_back(resourceGroup);
        }
    }
    
    for (auto item : resourceGroupsToDelete) {
        resourceGroupContainer->deleteObject(item.get());
    }
}

bool AudioTrack::addAudioFiles(const juce::StringArray& filenames,
                               double position,
                               std::function<void (std::string)> callback,
                               bool undo,
                               bool ontoClipAtPosition)
{
    auto addFiles = [&]
    {
        int destChannel = 0;
        std::shared_ptr<ResourceGroup> resourceGroup = nullptr;

        bool subGroupCreated = false;

        if (ontoClipAtPosition) {
            if (auto playListItem = getPlayListContainer()->itemAtAbsolutePosition(position,
                                                                                   audium::clocks)) {
                resourceGroup = playListItem->getRegion()->getResourceGroup();
            }
        }

        if (resourceGroup == nullptr) {
            resourceGroup = createNewResourceGroup();
            subGroupCreated = true;
        }
        else {
            destChannel = getNumAudioTrackChannels();
        }

        std::vector<std::shared_ptr<AudioResource>> resources;

        juce::String errors;

        for (auto i = 0; i < filenames.size(); i++) {
            juce::String fileError;
            auto audioFileResources = addAudioFile(resourceGroup, filenames[i], destChannel, fileError);
            if (audioFileResources.size() > 0) {
                for (auto resource : audioFileResources)
                    resources.push_back(resource);
            }
            else {
                if (errors.isNotEmpty())
                    errors += "; ";
                errors += fileError.isNotEmpty() ? fileError : filenames[i];
            }
        }

        if (resources.size() == 0)
        {
            NullCheckedInvocation::invoke (callback, errors.toStdString());
            return false;
        }

        if (subGroupCreated)
        {
            createDefaultPlayListItem(resources.front(), resourceGroup, position, audium::clocks);
        }

        return resources.size() > 0;
    };

    return undo ? applyAsUndoableEdit(getAudioTrackContainer(), addFiles, "File(s) added") : addFiles();
}

std::vector<std::shared_ptr<AudioResource>> AudioTrack::addAudioFile (std::shared_ptr<ResourceGroup> resourceGroup,
                                                                      const juce::File filename,
                                                                      int &destChannel,
                                                                      juce::String& error)
{
    std::vector<std::shared_ptr<AudioResource>> result;
    auto numResourcesLoaded = getAudioResources().size();
    auto url = URL (filename);
    auto chan = destChannel;
    getAudioResourceContainer().copyToAudioFileDirectoryIfNeeded(url);
    if (auto audioFormatReader = getAudioResourceContainer().getAudioFormatReaderForUrl(url)) {
        // addChannel stops at MAX_AUDIO_CHANNELS for the whole project; a file
        // past that would land on a track without channels, so refuse it here
        const auto trackChannels = getNumAudioTrackChannels();
        const auto channelsNeeded = std::max(trackChannels, destChannel + static_cast<int>(audioFormatReader->numChannels));
        const auto projectChannels = getAudioTrackContainer().getNumAudioTrackChannels();
        if (projectChannels + channelsNeeded - trackChannels > MAX_AUDIO_CHANNELS) {
            error = filename.getFileName() + ": needs " + juce::String(channelsNeeded - trackChannels)
                    + " more audio channel(s), but the project already uses " + juce::String(projectChannels)
                    + " of at most " + juce::String(MAX_AUDIO_CHANNELS);
            return result;
        }

        for (auto sourceChannel = 0; sourceChannel < audioFormatReader->numChannels; sourceChannel++) {
            auto audioResource = getAudioResourceContainer().addAudioResource(url,
                                                                              audioFormatReader,
                                                                              std::dynamic_pointer_cast<AudioTrack>(getSharedPtr()),
                                                                              resourceGroup,
                                                                              destChannel,
                                                                              sourceChannel);
            if (audioResource != nullptr) {
                auto voiceSource = getAudioResourceContainer().createTransportSourceForAudioResource(audioResource);
                if (voiceSource != nullptr)
                    destChannel += 1;
                
                result.push_back(audioResource);
            }
        }
        
        
        // apply stereo pan
        if (numResourcesLoaded == 0 &&
            audioFormatReader->numChannels == 2) {
            setPan(-1.f, chan);
            setPan(1.f, chan + 1);
        }
    }
    
    return result;
}

std::shared_ptr<PlayListItem> AudioTrack::createDefaultPlayListItem(std::shared_ptr<AudioResource> audioResource,
                                           std::shared_ptr<ResourceGroup> resourceGroup,
                                           double position,
                                           audium::TimeContextType context)
{
    // create default region
    juce::Range<double> defaultRange(0.0, audioResource->getFileLength(context));
    auto region = resourceGroup->getAudioRegionContainer()->createRegion(  audioResource->getFileNameWithoutExtension(),
                                                                    defaultRange,
                                                                    std::dynamic_pointer_cast<AudioTrack>(getSharedPtr()),
                                                                    resourceGroup,
                                                                    nullptr,
                                                                    context);
    
    // an empty name indicates a recording
    if (region->getName().isEmpty()) {
        jassert(audioResource->isRecording());
        auto take = getAudioTrackContainer().getAudioBusInterface()->getCurrentTake();
        auto takeString = juce::String(AudioRegionContainer::formatNumber(take));
        
        // Format as [Year-Month-Day Hour-Minute-Second]
        auto now = juce::Time::getCurrentTime();
        auto formattedStr = now.formatted ("[%Y-%m-%d_%H-%M-%S]");
        region->setName("take " + takeString + " " + formattedStr);
    }
    
    
    // create play list item
    auto newItem = getPlayListContainer()->createPlayListItemAtPositionUI(region, position, context);
    getPlayListContainer()->sortByPosition();
    return newItem;
}

double AudioTrack::getTotalLength(audium::TimeContextType context) const
{
    return getPlayListContainer()->getTotalLength(context);
}


std::vector<DspClipData> AudioTrack::getDspClipVector() const
{
    std::vector<DspClipData> result;
    DspClipData dspClipData;
    
    // iterate playlist items and it's transport sources
    for (const auto &item : getPlayListContainer()->getPlayListItems()) {
        for (const auto &voiceSource : item->getVoiceSources()) {
            if (voiceSource != nullptr) {
                dspClipData.active              = true;
                auto channel = voiceSource->getAudioResource().getChannelMapping().getDestinationChannel();
                dspClipData.clipGain            = static_cast<float>(item->getDynamics().getGain(channel));
                dspClipData.clipFadeInClocks    = item->getDynamics().getFadeIn(audium::clocks);
                dspClipData.clipFadeOutClocks   = item->getDynamics().getFadeOut(audium::clocks);
                dspClipData.clipFadeInStartClocks = item->getDynamics().getFadeInStart(audium::clocks);
                dspClipData.clipFadeOutEndClocks  = item->getDynamics().getFadeOutEnd(audium::clocks);
                dspClipData.clipFadeInCurve       = item->getDynamics().getFadeInCurve();
                dspClipData.clipFadeOutCurve      = item->getDynamics().getFadeOutCurve();
                dspClipData.clipData.regionData = item->getRegionData(audium::seconds);
                dspClipData.clipData.absolutePositionClocks = item->getAbsolutePosition(audium::clocks);
                dspClipData.clipSpeedRatio      = item->getSpeedRatio();
                dspClipData.clipStretchMode     = item->getStretchMode();
                dspClipData.clipTempoLocked     = item->isTempoLocked();
                dspClipData.clipTempo           = item->getClipTempo();
                
                dspClipData.voiceSourceIndex = voiceSourceContainer->getVoiceSourceIndex(voiceSource);
                result.push_back(dspClipData);
            }
        }
    }

    return result;
}

void AudioTrack::dropSelectedAudioRegions(PlayListPlace place, int itemIndex)
{
    std::vector<std::shared_ptr<AudioRegion>> regions;
    for (const auto& region : getSelectedAudioRegions())
        if (auto own = regionOfThisTrack(region))
            regions.push_back(own);

    // the first at the place, each further one following the one before it
    if (! regions.empty())
        playListContainer->createPlayListItemsUI(regions, place, itemIndex);
}

std::shared_ptr<AudioRegion> AudioTrack::regionOfThisTrack(std::shared_ptr<AudioRegion> region)
{
    if (this == region->getAudioTrack().get())
        return region;

    // create new sub group
    auto resourceGroup = createNewResourceGroup(region->getResourceGroup());
    return resourceGroup->getAudioRegionContainer()->createRegion(std::dynamic_pointer_cast<AudioTrack>(getSharedPtr()),
                                                                  resourceGroup,
                                                                  region);
}

std::vector<std::shared_ptr<AudioRegion>> AudioTrack::getSelectedAudioRegions() const
{
    std::vector<std::shared_ptr<AudioRegion>> regions;
    for (const auto& object : getSelectionManager()->getSelectedObjects())
        if (auto region = std::dynamic_pointer_cast<AudioRegion>(object))
            regions.push_back(region);
    return regions;
}

std::vector<std::shared_ptr<AudioRegion>> AudioTrack::getSelectedAudioRegionsById() const
{
    // each region's id once: finding it goes through all the track's regions
    std::vector<std::pair<int, std::shared_ptr<AudioRegion>>> byId;
    for (const auto& region : getSelectedAudioRegions())
        byId.emplace_back(getAudioRegionId(region), region);

    std::stable_sort(byId.begin(), byId.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });

    std::vector<std::shared_ptr<AudioRegion>> regions;
    for (const auto& entry : byId)
        regions.push_back(entry.second);
    return regions;
}

bool AudioTrack::dropSelectedAudioRegions(double pos, audium::TimeContextType context)
{
    // drop all selected regions
    const auto selectedRegions = getSelectedAudioRegionsById();

    if (selectedRegions.empty())
        return false;

    for (const auto& selected : selectedRegions) {
        auto region = regionOfThisTrack(selected);
        if (region == nullptr)
            continue;   // no region of this track could be made of it

        getPlayListContainer()->createPlayListItemAtPositionUI(region, pos, context);
        pos += region->getRegionData(context).getLength();
    }
    
    getPlayListContainer()->sortByPosition();
    return true;
}

void AudioTrack::dropPlayListItem(std::shared_ptr<PlayListItem> item,
                                  double pos,
                                  audium::TimeContextType context,
                                  bool newPlayListItem)
{
    auto region = item->getRegion();
    
    if (newPlayListItem) {
        // of this track: a clip of another track's play list brings its files along
        if (auto ownRegion = regionOfThisTrack(region)) {
            if (auto newItem = getPlayListContainer()->createPlayListItemAtPositionUI(ownRegion, pos, context)) {
                newItem->getDynamics().copyFrom(item->getDynamics());
                newItem->copySpeedFrom(*item);
            }
        }
    }
    else if (this != region->getAudioTrack().get()) { // drag on different track -> create region and play list item
        if (auto newRegion = regionOfThisTrack(region)) {
            auto newItem = getPlayListContainer()->createPlayListItemAtPositionUI(newRegion, pos, context);
            newItem->getDynamics().copyFrom(item->getDynamics());
            newItem->copySpeedFrom(*item);
            item->setSelected(false);
            newItem->setSelected(true);
            if (!ModifierKeys::currentModifiers.isAltDown()) {
                region->getAudioTrack()->getPlayListContainer()->deletePlayListItem(item.get(), false);
            }
        }
    }
    else {
        // same track
        if (ModifierKeys::currentModifiers.isAltDown()) {
            // copy
            if (auto newItem = getPlayListContainer()->createPlayListItemAtPositionUI(region, pos, context)) {
                newItem->getDynamics().copyFrom(item->getDynamics());
                newItem->copySpeedFrom(*item);
            }
        }
        else {
            // move
            item->setAbsolutePosition(pos, context);
        }
    }
    getPlayListContainer()->sortByPosition();
}

std::shared_ptr<AudioRegion> AudioTrack::getRegion(int rowNumber) const
{
    auto regions = getRegions();
    if (rowNumber >= 0 && rowNumber < regions.size()) {
        return regions[rowNumber];
    }
    return nullptr;
}

const std::vector<std::shared_ptr<AudioRegion>> AudioTrack::getRegions() const
{
    std::vector<std::shared_ptr<AudioRegion>> result;
    
    for (auto resourceGroup : resourceGroupContainer->getObjects()) {
        for (auto region : resourceGroup->getAudioRegionContainer()->getObjects()) {
            result.push_back(region);
        }
    }
    return result;
}

int AudioTrack::getAudioRegionId(std::shared_ptr<const AudioRegion> searchRegion) const
{
    auto regions = getRegions();
    auto it = std::find(regions.begin(), regions.end(), searchRegion);
    if (it != regions.end())
        return static_cast<int>(std::distance(regions.begin(), it));
    
    return -1; // not found
}

} // namespace audium

