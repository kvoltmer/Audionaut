//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Engine/Resource/AudioResource.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Resource/AudioResourceContainer.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/AudioSources/VoiceSource.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/Resource/ChannelMapping.h"
#include "Engine/Region/AudioRegionContainer.h"


namespace audium {

AudioResource::AudioResource(AudioResourceContainer& audioResourceContainer_,
                             std::shared_ptr<AudioTrack> audioTrack_,
                             std::shared_ptr<ResourceGroup> resourceGroup_,
                             juce::URL url_,
                             std::shared_ptr<juce::AudioFormatReader> reader_,
                             int destChannel,
                             int sourceChannel) :
    audioFormatReader(reader_),
    owner(audioResourceContainer_),
    audioTrack(audioTrack_),
    resourceGroup(resourceGroup_),
    url(url_)
{
    channelMapping = std::make_unique<audium::ChannelMapping>();
    
    if (destChannel >= 0 &&
        sourceChannel >= 0) {
        audioTrack->ensureNumChannels(destChannel + 1);
        channelMapping->setOutputChannelMapping(sourceChannel, destChannel);
    }
}


AudioResource::~AudioResource()
{
}

std::shared_ptr<VoiceSource> AudioResource::createNewTransportSource()
{
    auto voiceSource = audioTrack->getVoiceSourceContainer()->createAndAddVoiceSource(*this);
    
    auto sampleRate = 44100.0;
    auto numSamples = 512;
    auto device = owner.getAudioDeviceManager()->getCurrentAudioDevice();
    if (device != nullptr) {
        sampleRate = device->getCurrentSampleRate();
        numSamples = device->getCurrentBufferSizeSamples();
    }
    
    voiceSource->prepareToPlay(numSamples, sampleRate);
    
    return voiceSource;
}

const juce::String AudioResource::getFileNameWithoutExtension() const
{
    if (url.isLocalFile())
        return url.getLocalFile().getFileNameWithoutExtension();
    
    return "";
}

const juce::String AudioResource::getFullPathName() const
{
    if (url.isLocalFile())
        return url.getLocalFile().getFullPathName();
    
    return "not a local file";
}

juce::File AudioResource::getLocalFile() const
{
    if (url.isLocalFile())
        return url.getLocalFile();

    return {};
}

const juce::String AudioResource::getRelativePath(const juce::File &directoryToBeRelativeTo) const
{
    if (url.isEmpty() && isRecording()) {
        auto outChannel = getOutputChannelNumber();
        auto file = getAudioTrack()->getAudioTrackContainer().audioBusInterface->getRecordedAudioFile(outChannel);
        return file.getRelativePathFrom(directoryToBeRelativeTo);
    }
    else if (url.isLocalFile())
        return url.getLocalFile().getRelativePathFrom(directoryToBeRelativeTo);
    else
        return url.toString(false);
}

double AudioResource::getSampleRate() const
{
    if (audioFormatReader != nullptr) {
        return audioFormatReader->sampleRate;
    }
    else if (auto device = getContainer().getAudioDeviceManager()->getCurrentAudioDevice()) {
        return device->getCurrentSampleRate();
    }
    return 44100.0;
}

unsigned int AudioResource::getNumAudioFileChannels() const
{
    if (audioFormatReader != nullptr) {
        return audioFormatReader->numChannels;
    }
    return numChannels;
}

unsigned int AudioResource::getBitDepth() const
{
    if (audioFormatReader != nullptr) {
        return audioFormatReader->bitsPerSample;
    }
    return 24;
}


double AudioResource::getFileLength(audium::TimeContextType context) const
{
    auto length = lengthInSeconds;
    
    if (audioFormatReader != nullptr &&
        audioFormatReader->sampleRate > 0.0) {
        length = audioFormatReader->lengthInSamples / audioFormatReader->sampleRate;
    }
    
    if (context == audium::seconds) {
        return length;
    }
    else if (context == audium::clocks) {
        return owner.getTempoProvider()->secondsToClocks(length);
    }
    
    jassertfalse;
    return 0.0;
}

double AudioResource::getRecordedLength(audium::TimeContextType context) const
{
    // a finished take: its file says how long it is. The channel's recorder
    // may be gone by now (its record button switched off) or on the next take.
    if (! isRecording() && ! isMissing())
        return getFileLength(context);

    auto outChannel = getOutputChannelNumber();
    auto audioBusInterface = getAudioTrack()->getAudioTrackContainer().audioBusInterface;
    auto length = audioBusInterface->getRecordedLength(outChannel);
    
    if (context == audium::seconds) {
        return length;
    }
    else if (context == audium::clocks) {
        return owner.getTempoProvider()->secondsToClocks(length);
    }

    jassertfalse;
    return length;
}

int AudioResource::getOutputChannelNumber() const
{
    auto channelOffset = getAudioTrack()->getChannelOffset();
    auto dstChannel = getChannelMapping().getDestinationChannel();
    return dstChannel + channelOffset;
}

bool AudioResource::loadRecordedAudioFile()
{
    auto audioBusChannel = getOutputChannelNumber();
    auto audioBusInterface = getAudioTrack()->getAudioTrackContainer().audioBusInterface;
    
    // audio resrouce without audioFormatReader -> recording
    if (isRecording() &&
        not audioBusInterface->isRecording(audioBusChannel)) {
        auto file = audioBusInterface->getRecordedAudioFile(audioBusChannel);
        
        if (file.existsAsFile()) {
            juce::URL theUrl(file);
            setUrl(theUrl);
            audioFormatReader = getAudioTrack()->getAudioResourceContainer().getAudioFormatReaderForUrl(theUrl);
            jassert(audioFormatReader);
            return (audioFormatReader != nullptr);
        }
        else {
            // hu?
            jassertfalse;
        }
    }
    return false;
}

bool AudioResource::writeToJson (json& output)
{
    output["relative_file_path"]    = getRelativePath(owner.getSerializationBaseDirectory()).toStdString();
    output["number_of_channels"]    = getNumAudioFileChannels();
    if (not isRecording())
        output["length_in_seconds"]     = getFileLength(audium::seconds);
    
    channelMapping->writeToJson(output);
    
    return true;
}

void AudioResource::relocate (const juce::URL& newUrl, std::shared_ptr<juce::AudioFormatReader> newReader)
{
    jassert(newReader != nullptr);

    url = newUrl;
    audioFormatReader = newReader;
    missing = (newReader == nullptr);

    if (newReader != nullptr && newReader->sampleRate > 0.0)
        setStoredFileInfo(static_cast<int>(newReader->numChannels),
                          static_cast<double>(newReader->lengthInSamples) / newReader->sampleRate);
}

void AudioResource::setStoredFileInfo (int numberOfChannels, double fileLengthInSeconds)
{
    numChannels = numberOfChannels;
    lengthInSeconds = fileLengthInSeconds;
}

const juce::URL AudioResource::urlFromJson (json& input, const juce::File& baseDirectory)
{
    juce::String filePath;

    // relative path is always a local file
    if (input.contains("relative_file_path")) {
        juce::String relPath = input["relative_file_path"].template get<std::string>();
        // an empty path would resolve to the base directory itself
        if (relPath.isNotEmpty()) {
            filePath = baseDirectory.getChildFile(relPath).getFullPathName();
            if (File(filePath).existsAsFile())
                return URL(File(filePath));
        }
    }

    if (input.contains("absolute_file_path")) {
        const juce::String absolutePath = input["absolute_file_path"].template get<std::string>();

        juce::URL absolute_url(absolutePath);
        if (absolute_url.isLocalFile() && absolute_url.getLocalFile().existsAsFile()) {
            return absolute_url;
        }

        if (filePath.isEmpty() && juce::File::isAbsolutePath(absolutePath))
            filePath = absolutePath;
    }

    // No file is named at all: there is nothing a missing resource could be
    // known by or located as, so the project is not readable.
    if (filePath.isEmpty())
        throw std::runtime_error("An audio file of the project has no file path.");

    // the file is missing: the project still opens, and the resource keeps
    // the place the file is expected at until the user locates it
    std::cout << "warning: audio file does not exist: " << filePath << std::endl;

    return URL(File(filePath));
}

bool AudioResource::readFromJson (json& input, bool rebuild)
{
    if (input.contains("number_of_channels"))
        numChannels = input["number_of_channels"].template get<int>();
    
    if (input.contains("length_in_seconds"))
        lengthInSeconds = input["length_in_seconds"].template get<double>();
    else {
        lengthInSeconds = getFileLength(audium::seconds);
    }
    return channelMapping->readFromJson(input, rebuild);
}

} // namespace audium
