
//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "AudioBusInterface.h"
#include "Engine/Recording/Recording.h"
#include "Engine/Core/HeadlessMode.h"

namespace audium
{

void AudioBusInterface::prepareToPlay (int samplesPerBlockExpected, double sampleRate)
{
    audioBusRenderer->prepareToPlay(samplesPerBlockExpected, sampleRate);
}

void AudioBusInterface::setNumAudioBusChannels(int numChannels)
{
    audioBusRenderer->setNumAudioBusChannels(numChannels);
}

int AudioBusInterface::getNumAudioBusChannels() const noexcept
{
    return audioBusRenderer->getNumAudioBusChannels();
}

void AudioBusInterface::setChannelData(const int channelNumber, const AudioChannelData data)
{
    if (audioBusRenderer->getChannelData(channelNumber).record != data.record) {
        setRecordEnabled(channelNumber, data.record);
    }
    
    auto ptr = audioBusRenderer.get();
    postCommand([ptr, channelNumber, data] {
        ptr->setChannelData(channelNumber, data);
    });
}

void AudioBusInterface::postCommand (std::function<void()> command)
{
    // a full fifo drops the command and the render thread misses a layout
    // change or a plan: the factory sizes it for the longest burst an edit
    // posts, so this is a bug, not a load condition
    const auto queued = lockFreeCommander->fifo.push (std::move (command));
    jassert (queued);
    juce::ignoreUnused (queued);

    // With no audio device running there is no render callback to drain the
    // fifo (drops on full) - pump it synchronously. Runtime check so the GUI
    // binary's in-app CLI mode gets the same treatment.
    if (pumpsCommandsSynchronously.value_or (HeadlessMode::isHeadless() || ! deviceRunning.load (std::memory_order_relaxed)))
        lockFreeCommander->invoke();
}

void AudioBusInterface::resetInserts() noexcept
{
    audioBusRenderer->resetInserts();
}

int AudioBusInterface::getOutputLatencySamples() const noexcept
{
    return audioBusRenderer->getOutputLatencySamples();
}

double AudioBusInterface::getEffectTailSeconds() const noexcept
{
    return audioBusRenderer->getEffectTailSeconds();
}

const AudioChannelData AudioBusInterface::getChannelData(const int channelNumber) const
{
    return audioBusRenderer->getChannelData(channelNumber);
}

void AudioBusInterface::setRecordEnabled(const int channelNumber,
                                         bool bEnabled)
{
    // The recorder is created (arm) or stopped and retired (disarm) right
    // here on the message thread, so record() can use it at once; the audio
    // thread is only handed the pointer to feed - or null - and its command
    // acknowledges the hand-over that lets Recording free retired ones.
    auto recorder = audioBusRenderer->getRecording()->setRecordEnabled(channelNumber, bEnabled);

    // async!!!
    auto ptr = audioBusRenderer.get();
    lockFreeCommander->fifo.push([ptr, channelNumber, recorder] {
        ptr->setRecordEnabled(channelNumber, recorder != nullptr);
        ptr->getRecording()->publishRecorder(channelNumber, recorder);
    });
}

void AudioBusInterface::record(bool start, const int channelNumber, const double positionClocks, const double trackInputPositionClocks)
{
    auto recording = audioBusRenderer->getRecording();
    recording->record(start, channelNumber, positionClocks);

    if (start && trackInputPositionClocks >= 0.0) {
        const auto first = channelNumber < 0 ? 0 : channelNumber;
        const auto end = channelNumber < 0 ? MAX_AUDIO_CHANNELS : channelNumber + 1;
        for (auto k = first; k < end; ++k)
            if (recording->isArmed(k) && takesTrackInputPlacement(k))
                recording->setRecordingStartPosition(k, trackInputPositionClocks);
    }
}

bool AudioBusInterface::takesTrackInputPlacement(int busChannel) const
{
    const auto recording = audioBusRenderer->getRecording();
    const auto trackId = getChannelData(busChannel).trackId;
    auto any = false;

    for (auto k = 0; k < MAX_AUDIO_CHANNELS; ++k) {
        const auto data = getChannelData(k);
        if (data.trackId != trackId || ! recording->isArmed(k))
            continue;
        if (! data.hasTrackInput())
            return false;
        any = true;
    }

    return any;
}

int AudioBusInterface::getTrackInputRecordingLatencySamples() const noexcept
{
    return audioBusRenderer->getPreFaderLatencySamples();
}

int AudioBusInterface::getCurrentTake() const
{
    return audioBusRenderer->getRecording()->getCurrentTake();
}

std::shared_ptr<audium::AudioThumbnail> AudioBusInterface::getRecordingThumbnail(int channelNumber) const
{
    auto recorder = audioBusRenderer->getRecording()->getAudioRecorder(channelNumber);
    if (recorder != nullptr)
        return recorder->getRecordingThumbnail();
    
    return nullptr;
}

const juce::File AudioBusInterface::getRecordedAudioFile(int channelNumber)
{
    auto file = audioBusRenderer->getRecording()->getRecordedFile(channelNumber);
    jassert(file.existsAsFile());
    return file;
}

const double AudioBusInterface::getRecordedLength(int channelNumber) const
{
    auto recorder = audioBusRenderer->getRecording()->getAudioRecorder(channelNumber);
    if (recorder != nullptr)
        return recorder->getTotalLength();
    else
        return 0.0;
}

const double AudioBusInterface::getRecordingStartPosition(int channelNumber) const
{
    return audioBusRenderer->getRecording()->getRecordingStartPosition(channelNumber);
}

bool AudioBusInterface::isRecording(int channelNumber) const
{
    auto recorder = audioBusRenderer->getRecording()->getAudioRecorder(channelNumber);
    if (recorder != nullptr)
        return recorder->isRecording();
    else
        return false;
}

bool AudioBusInterface::anyChannelRecording() const
{
    for (auto i = 0; i < MAX_AUDIO_CHANNELS; ++i) {
        if (auto recorder = audioBusRenderer->getRecording()->getAudioRecorder(i)) {
            if (recorder->isRecording())
                return true;
        }
    }
    return false;
}

void AudioBusInterface::setMasterGain(const float newGain)
{
    auto ptr = audioBusRenderer.get();
    lockFreeCommander->fifo.push([ptr, newGain] {
        ptr->setMasterGain(newGain);
    });
}

void AudioBusInterface::setMasterPan (const float newPan)
{
    auto ptr = audioBusRenderer.get();
    lockFreeCommander->fifo.push ([ptr, newPan] { ptr->setMasterPan (newPan); });
}

void AudioBusInterface::setMasterMute (const bool mute)
{
    auto ptr = audioBusRenderer.get();
    lockFreeCommander->fifo.push ([ptr, mute] { ptr->setMasterMute (mute); });
}

void AudioBusInterface::resetGains()
{
    auto ptr = audioBusRenderer.get();
    lockFreeCommander->fifo.push([ptr] {
        ptr->resetGains();
    });
}

void AudioBusInterface::setStemExport(bool bStemExport)
{
    // direct call, not via fifo: the device callback is bypassed during export,
    // so nothing would drain the fifo (see AudioExporter)
    audioBusRenderer->setStemExport(bStemExport);
}

void AudioBusInterface::stopAllVoices()
{
    auto ptr = audioBusRenderer.get();
    lockFreeCommander->fifo.push([ptr] {
        ptr->getPlayback()->stopAllVoices();
    });
}

const float AudioBusInterface::getChannelLevel(const int channelNumber) const
{
    return audioBusRenderer->getChannelLevel(channelNumber);
}

const float AudioBusInterface::getRecordingLevel(const int channelNumber) const
{
    return audioBusRenderer->getRecordingLevel(channelNumber);
}

const float AudioBusInterface::getMasterLevel(const int channelNumber) const
{
    return audioBusRenderer->getMasterLevel(channelNumber);
}

} // namespace audium
