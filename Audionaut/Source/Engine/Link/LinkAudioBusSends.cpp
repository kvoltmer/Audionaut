//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "LinkAudioBusSends.h"

#include <algorithm>

#include "Engine/Core/MessageThreadAssert.h"
#include "Engine/Effects/AuxBus.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Playback/AudioBusInterface.h"

namespace audium
{

namespace
{
    constexpr int refreshIntervalMs = 250;
}

LinkAudioBusSends::LinkAudioBusSends (std::shared_ptr<LinkEngine> linkEngine_, std::shared_ptr<AudioBusInterface> audioBusInterface_) :
    linkEngine (std::move (linkEngine_)),
    audioBusInterface (std::move (audioBusInterface_)),
    adoption (std::make_shared<Adoption>())
{
    // the switch is the message thread's: the channels come and go with it at once
    linkEngine->onLinkAudioEnabledChanged = [this] { refresh(); };
}

LinkAudioBusSends::~LinkAudioBusSends()
{
    stopTimer();
    linkEngine->onLinkAudioEnabledChanged = nullptr;
}

void LinkAudioBusSends::setSource (std::weak_ptr<AudioTrackContainer> container) noexcept
{
    source = std::move (container);
}

std::vector<LinkAudioBusSends::Channel> LinkAudioBusSends::channelsOfModel() const
{
    std::vector<Channel> result;
    const auto container = source.lock();
    if (container == nullptr)
        return result;

    for (const auto& track : container->getAudioTracks())
        if (track != nullptr)
            result.push_back ({ Kind::track, track->getId(), track->getAudioTrackName().toStdString() });

    for (const auto& aux : container->getAuxBuses().getBuses())
        if (aux != nullptr)
            result.push_back ({ Kind::aux, aux->getId(), aux->getName() });

    return result;
}

void LinkAudioBusSends::refresh()
{
    AUDIUM_ASSERT_MESSAGE_THREAD
    releaseRetired();

    const auto enabled = linkEngine->isLinkAudioEnabled();
    auto wanted = enabled ? channelsOfModel() : std::vector<Channel>();
    if (wanted != channels)
        setChannels (std::move (wanted));

    // while Link Audio is on the model is watched; off, only until the last table is freed
    if (enabled || ! retired.empty())
        startTimer (refreshIntervalMs);
    else
        stopTimer();
}

void LinkAudioBusSends::setChannels (std::vector<Channel> newChannels)
{
    AUDIUM_ASSERT_MESSAGE_THREAD
    releaseRetired();

    auto table = std::make_unique<Table>();
    table->serial = ++lastSerial;
    table->entries.reserve (newChannels.size());

    for (const auto& channel : newChannels)
    {
        // a bus that had a channel keeps it, under its name of now
        std::shared_ptr<LinkAudioSend> send;
        if (current != nullptr)
        {
            for (size_t i = 0; i < current->entries.size(); ++i)
            {
                const auto& entry = current->entries[i];
                if (entry.kind == channel.kind && entry.id == channel.id)
                {
                    send = entry.send;
                    if (channels[i].name != channel.name)
                        send->setName (channel.name);
                    break;
                }
            }
        }

        if (send == nullptr)
            send = std::make_shared<LinkAudioSend> (*linkEngine->getLink(), channel.name, maxFrames);

        table->entries.push_back ({ channel.kind, channel.id, std::move (send) });
    }

    if (current != nullptr)
        retired.push_back (std::move (current));
    current = std::move (table);
    channels = std::move (newChannels);

    // adopted at the top of a block, or here and now where no device runs
    audioBusInterface->postCommand ([state = adoption, published = current.get(), serial = current->serial]
    {
        state->table.store (published, std::memory_order_relaxed);
        state->serial.store (serial, std::memory_order_release);
    });

    releaseRetired();
    if (! retired.empty() && ! isTimerRunning())
        startTimer (refreshIntervalMs);
}

void LinkAudioBusSends::prepare (int maxFramesPerBlock)
{
    AUDIUM_ASSERT_MESSAGE_THREAD
    if (maxFramesPerBlock <= 0)
        return;

    maxFrames = maxFramesPerBlock;
    if (current != nullptr)
        for (const auto& entry : current->entries)
            entry.send->prepare (maxFrames);
}

bool LinkAudioBusSends::hasChannels() const noexcept
{
    const auto* table = adoption->table.load (std::memory_order_relaxed);
    return table != nullptr && ! table->entries.empty();
}

bool LinkAudioBusSends::send (Kind kind, int id, const juce::dsp::AudioBlock<const float>& block,
                              double beatsAtBlockBegin, double quantum, double sampleRate) noexcept
{
    const auto* table = adoption->table.load (std::memory_order_relaxed);
    if (table == nullptr)
        return false;

    for (const auto& entry : table->entries)
        if (entry.kind == kind && entry.id == id)
            return linkEngine->send (*entry.send, block, beatsAtBlockBegin, quantum, sampleRate);

    return false;
}

void LinkAudioBusSends::releaseRetired()
{
    AUDIUM_ASSERT_MESSAGE_THREAD
    if (retired.empty())
        return;

    // a table older than the adopted one is read by nobody: the render
    // thread adopts at the top of a block and sends from the new one
    const auto done = adoption->serial.load (std::memory_order_acquire);
    retired.erase (std::remove_if (retired.begin(), retired.end(),
                                   [done] (const std::unique_ptr<Table>& table) { return table->serial < done; }),
                   retired.end());
}

void LinkAudioBusSends::timerCallback()
{
    refresh();
}

} // namespace audium
