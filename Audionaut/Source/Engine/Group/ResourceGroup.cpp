//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "ResourceGroup.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/Region/AudioRegionContainer.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/Channel/AudioChannel.h"

namespace audium {

ResourceGroup::ResourceGroup(AudioTrack& audioTrack_,
                             std::shared_ptr<AudioRegionContainer> audioRegionContainer_,
                             std::shared_ptr<SelectionManager> selectionManager_) :
    Selectable(selectionManager_),
    audioTrack(audioTrack_),
    audioRegionContainer(audioRegionContainer_)
{
}

ResourceGroup::~ResourceGroup()
{
}

void ResourceGroup::cleanup()
{
    cleanupAudioRegions();
    cleanupAudioResources();
}

void ResourceGroup::cleanupAudioRegions()
{
    audioRegionContainer->cleanup();
}

void ResourceGroup::cleanupAudioResources()
{
    const auto audioResources = getAudioResources();
    for (auto resource : audioResources)
    {
        getAudioTrack().getAudioResourceContainer().removeAudioResource(resource);
    }
    jassert(getAudioResources().size() == 0);
}

bool ResourceGroup::writeToJson (json& output)
{
    return writeChannelToJson(output, nullptr);
}

bool ResourceGroup::writeChannelToJson (json& output, AudioChannel* audioChannel)
{
    for (auto resource : getAudioResources()) {
        if (audioChannel == nullptr
            || resource->getChannelMapping().containsDestinationChannelNumber(audioChannel->getChannelNumber())) {
            json j;
            resource->writeToJson(j);
            output["resources"] += j;
        }
    }
    
    audioRegionContainer->writeToJson(output);

    return true;
}

std::shared_ptr<AudioResource> ResourceGroup::addAudioResourceFromUrl(juce::URL url)
{
    std::shared_ptr<AudioTrack> track       = std::dynamic_pointer_cast<AudioTrack> (getAudioTrack().getSharedPtr());
    std::shared_ptr<ResourceGroup> resourceGroup = std::dynamic_pointer_cast<ResourceGroup> (getSharedPtr());
    
    // A file that is gone, or cannot be read as audio, still gets its resource:
    // a missing one, without a reader, so the project opens and the file can
    // be located afterwards. A resource that names no file is the placeholder
    // of a recording, as before.
    const auto namesFile = url.isLocalFile();
    std::shared_ptr<juce::AudioFormatReader> audioFormatReader;
    if (namesFile && url.getLocalFile().existsAsFile()) {
        // url is changed if the audio file was copied to our Media/Audio directory
        track->getAudioResourceContainer().copyToAudioFileDirectoryIfNeeded(url);
        audioFormatReader = track->getAudioResourceContainer().getAudioFormatReaderForUrl(url);
    }

    auto resource           = track->getAudioResourceContainer().addAudioResource(url,
                                                                                  audioFormatReader,
                                                                                  track,
                                                                                  resourceGroup,
                                                                                  -1,
                                                                                  -1,
                                                                                  namesFile && audioFormatReader == nullptr);
    return resource;
}

void ResourceGroup::mergeFromJson(json& input, int destinationChannel)
{
    // we use the shared_ptr
    std::shared_ptr<AudioTrack> track = std::dynamic_pointer_cast<AudioTrack> (getAudioTrack().getSharedPtr());
    std::shared_ptr<ResourceGroup> resourceGroup = std::dynamic_pointer_cast<ResourceGroup> (getSharedPtr());
    
    auto jsonResources = input["resources"];
    auto resources = getAudioResources();
    
    for (auto& jsonResource : jsonResources) {
        auto url = AudioResource::urlFromJson(jsonResource, getAudioTrack().getAudioResourceContainer().getSerializationBaseDirectory());
        
        if (auto resource = addAudioResourceFromUrl(url)) {
            resource->readFromJson(jsonResource, false);
            if (destinationChannel >= 0) {
                auto sourceChannel = resource->getChannelMapping().getSourceChannel();
                resource->getChannelMapping().setOutputChannelMapping(sourceChannel, destinationChannel);
            }
        }
    }
        
    audioRegionContainer->mergeFromJson(input, destinationChannel);
}

bool ResourceGroup::readFromJson (json& input, bool rebuild)
{
    json output;
    writeToJson(output);
    if (input == output) {
        std::cout << "skip ResourceGroup::readFromJson" << std::endl;
        return true;
    }
    
    // we use the shared_ptr
    std::shared_ptr<AudioTrack> track = std::dynamic_pointer_cast<AudioTrack> (getAudioTrack().getSharedPtr());
    std::shared_ptr<ResourceGroup> resourceGroup = std::dynamic_pointer_cast<ResourceGroup> (getSharedPtr());
    
    auto jsonResources = input["resources"];
    auto resources = getAudioResources();
    
    if (!rebuild && resources.size() != jsonResources.size()) {
        rebuild = true;
    }
    
    if (rebuild) {
        cleanup();
    }
    
    auto r = 0;
    for (auto& jsonElement : jsonResources) {
        auto url = AudioResource::urlFromJson(jsonElement, getAudioTrack().getAudioResourceContainer().getSerializationBaseDirectory());
        
        std::shared_ptr<AudioResource> resource = nullptr;
        if (rebuild) {
            resource = addAudioResourceFromUrl(url);
        }
        else {
            resource = resources[r];
        }
        
        if (resource == nullptr) {
            return false;
        }
        
        if (! resource->readFromJson(jsonElement, rebuild))
            return false;

        r++;
    }
        
    return audioRegionContainer->readFromJson(input, rebuild);
}

std::vector<std::shared_ptr<AudioResource>> ResourceGroup::getAudioResources() const
{
    return audioTrack.getAudioResourceContainer().getAudioResourcesForResourceGroup(this);
}

int ResourceGroup::getNumChannels() const
{
    return audioTrack.getNumAudioTrackChannels();
}

std::shared_ptr<AudioResource> ResourceGroup::getAudioResourceAtChannel(int channelNumber) const
{
    for (auto resource : getAudioResources())
    {
        if (resource->getChannelMapping().containsDestinationChannelNumber(channelNumber))
            return resource;
    }
    return nullptr;
}

const juce::String ResourceGroup::getName() const
{
    const auto audioResources = getAudioResources();
    if (audioResources.size() > 0)
        return audioResources[0]->getFileNameWithoutExtension();
    
    return juce::String();
}

const int ResourceGroup::getId() const
{
    auto resourceGroup = std::dynamic_pointer_cast<const ResourceGroup>(getSharedPtr());
    return audioTrack.resourceGroupContainer->getIndex(resourceGroup);
}

double ResourceGroup::getMaxLength(audium::TimeContextType context) const
{
    if (getAudioResources().size() == 0)
        std::cout << "ResourceGroup::getMaxLength -> getAudioResources().size() == 0" << std::endl;
    
    auto maxLength = 0.0;
    for (auto res : getAudioResources()) {
        maxLength = std::max(maxLength, res->getFileLength(context));
    }
    
    return maxLength;
}

} // namespace audium
