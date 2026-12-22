//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "AudioChannel.h"
#include "Engine/AudioSources/VoiceSourceContainer.h"
#include "Engine/Playback/Playback.h"
#include "Engine/Playback/AudioBusRenderer.h"
#include "Engine/Core/LockFreeCommander.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Effects/MixerPlanner.h"

namespace audium {

// Out of line: the send list takes the container's planner, which the header only knows by name.
AudioChannel::AudioChannel(AudioTrack &audioTrack_,
                           std::shared_ptr<SelectionManager> selectionManager_,
                           std::shared_ptr<AudioBusInterface> audioBusInterface_) :
    Selectable(selectionManager_),
    sends(audioTrack_.getAudioTrackContainer().getMixerPlanner()),
    audioTrack(audioTrack_),
    audioBusInterface(audioBusInterface_)
{
}

int AudioChannel::getChannelHeight() const noexcept {
    if (audioTrack.getViewState().getMinimized())
        return 0;
    
    return data.height;
}

void AudioChannel::setGain(const float newGain)
{
    data.gain = newGain;
    commitChannelData();
}

float AudioChannel::getGain() const noexcept
{
    return data.gain;
}

void AudioChannel::setPan(const float newPan)
{
    data.pan = newPan;
    commitChannelData();
}

float AudioChannel::getPan() const noexcept
{
    return data.pan;
}

void AudioChannel::setMute(bool bMute)
{
    data.mute = bMute;
    commitChannelData();
}
bool AudioChannel::getMute() const noexcept
{
    return data.mute;
}

void AudioChannel::setSolo(bool bSolo)
{
    data.solo = bSolo;
    commitChannelData();
}

bool AudioChannel::getSolo() const noexcept
{
    return data.solo;
}

void AudioChannel::setInputChannel(const int newInputChannel)
{
    const auto hadTrackInput = data.hasTrackInput();
    data.inputChannel = newInputChannel;
    data.inputTrack = -1;   // a hardware input takes the place of a track
    data.inputTrackChannel = 0;
    commitChannelData();

    if (hadTrackInput)
        requestPlanRebuild();
}

bool AudioChannel::setInputTrack(const int sourceTrack, const int sourceChannel)
{
    auto& container = audioTrack.getAudioTrackContainer();
    const auto source = container.getAudioTrack(sourceTrack);
    if (source == nullptr || container.wouldCreateInputCycle(audioTrack.getId(), sourceTrack))
        return false;

    const auto isSide = sourceChannel == AudioChannelData::trackOutputLeft || sourceChannel == AudioChannelData::trackOutputRight;
    if (! isSide && ! juce::isPositiveAndBelow(sourceChannel, source->getNumAudioTrackChannels()))
        return false;

    data.inputTrack = sourceTrack;
    data.inputTrackChannel = sourceChannel;
    commitChannelData();
    requestPlanRebuild();
    return true;
}

void AudioChannel::requestPlanRebuild()
{
    // which track feeds which is structure: the plan orders the tracks by it
    if (auto* planner = audioTrack.getAudioTrackContainer().getMixerPlanner())
        planner->requestRebuild();
}

void AudioChannel::setOutputChannel(const int newOutputChannel)
{
    data.outputChannel = newOutputChannel;
    commitChannelData();
}

void AudioChannel::setRecordEnabled(bool bEnabled)
{
    auto numInputChannels = 0;

#if AUDIONAUT_HEADLESS
    numInputChannels = 1;
#else
    auto currentDevice = getAudioTrack().getAudioResourceContainer().getAudioDeviceManager()->getCurrentAudioDevice();

    if (currentDevice != nullptr) {
        numInputChannels = currentDevice->getActiveInputChannels().countNumberOfSetBits();
    }
#endif

    const auto effectiveInput = data.inputChannel >= 0 ? data.inputChannel : getChannelNumber();
    // a track input needs no device: the source track is always there
    if (data.hasTrackInput() || effectiveInput < numInputChannels) {
        data.record = bEnabled;
        audioBusInterface->setRecordEnabled(getChannelNumber() + audioTrack.getChannelOffset(), bEnabled);
    }
    else {
        data.record = false;
        std::cout << "Error, no audio input " << effectiveInput << " available at channel " << getChannelNumber() << std::endl;
    }
    
    commitChannelData();
}

bool AudioChannel::isRecording() const
{
    return audioBusInterface->isRecording(getChannelNumber() + audioTrack.getChannelOffset());
}

bool AudioChannel::isRecordEnabled() const noexcept
{
    jassert(data.record == audioBusInterface->getChannelData(getChannelNumber() + audioTrack.getChannelOffset()).record);
    return data.record;
}

void AudioChannel::commitChannelData()
{
    data.channelNumber = getChannelNumber();
    data.trackId = audioTrack.getId();
    audioBusInterface->setChannelData(getChannelNumber() + audioTrack.getChannelOffset(), data);
}

} // namespace audium


