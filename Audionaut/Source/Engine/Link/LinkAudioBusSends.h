//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include "LinkEngine.hpp"
#include "LinkAudioSend.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace audium
{

class AudioBusInterface;
class AudioTrackContainer;

/**
    The Link Audio channels of the mixer's buses besides the main mix: one
    per track and one per aux return, named as the track or the aux, for as
    long as Link Audio is on. A receiver finds them beside "Main" and takes
    any of them on its own.

    The channels follow the model. While Link Audio is on, a timer compares
    the tracks and aux buses with the channels there are and, on a
    difference, builds the table anew on the message thread: a bus that is
    still there keeps its channel (a rename renames it, so a listener stays
    connected), a new one gets one, and the channel of a bus that went is
    withdrawn. The render thread adopts a table through a command in the
    renderer's queue, at the top of a block; a table it has moved past is
    freed on the message thread, and the channels only that table held go
    with it (as MixPlanContainer does it with the plans). With Link Audio
    off there are no channels: each one keeps buffers of its own.

    A track's channel carries what the track gives to the main mix (after
    its inserts, faders, mutes and pans), an aux's what its return gives.
*/
class LinkAudioBusSends : private juce::Timer
{
public:
    enum class Kind { track, aux };

    /// One bus to offer: a track or an aux by its id, under this name.
    struct Channel
    {
        Kind kind = Kind::track;
        int id = -1;
        std::string name;

        bool operator== (const Channel& other) const noexcept { return kind == other.kind && id == other.id && name == other.name; }
    };

    LinkAudioBusSends (std::shared_ptr<LinkEngine> linkEngine, std::shared_ptr<AudioBusInterface> audioBusInterface);
    ~LinkAudioBusSends() override;

    /// The model the channels follow. Message thread.
    void setSource (std::weak_ptr<AudioTrackContainer> container) noexcept;

    /**
        Message thread: brings the channels in line with the model and with
        whether Link Audio is on. The timer calls it while Link Audio is on;
        where no message loop runs (tests) it is called by hand.
    */
    void refresh();

    /// Message thread: these channels and no others. What refresh() calls with the model's buses.
    void setChannels (std::vector<Channel> channels);

    /// Message thread: the channels of the table built last.
    const std::vector<Channel>& getChannels() const noexcept { return channels; }

    /// Message thread, a device about to start: the longest block send() will be given.
    void prepare (int maxFramesPerBlock);

    /// Render thread: whether the adopted table has any channel, so a block without listeners-to-be costs one load.
    bool hasChannels() const noexcept;

    /**
        Render thread, after LinkEngine::audioCallback of the same block:
        offers a block of the bus to its channel's listeners, see
        LinkEngine::send.

        @return whether it went out: false also for a bus without a channel.
    */
    bool send (Kind kind, int id, const juce::dsp::AudioBlock<const float>& block,
               double beatsAtBlockBegin, double quantum, double sampleRate) noexcept;

    /// Message thread: frees the tables the render thread has moved past; otherwise the timer does.
    void releaseRetired();

    size_t getNumRetired() const noexcept { return retired.size(); }

    /// A channel's buffers before a device said how long its blocks are.
    static constexpr int defaultMaxFrames = 512;

private:
    struct Table
    {
        struct Entry
        {
            Kind kind;
            int id;
            std::shared_ptr<LinkAudioSend> send;
        };

        std::vector<Entry> entries;
        std::uint64_t serial = 0;
    };

    /// What the render thread runs; shared with the adopting command, which may outlive this object in the queue.
    struct Adoption
    {
        std::atomic<const Table*> table { nullptr };
        std::atomic<std::uint64_t> serial { 0 };
    };

    void timerCallback() override;
    std::vector<Channel> channelsOfModel() const;

    std::shared_ptr<LinkEngine> linkEngine;
    std::shared_ptr<AudioBusInterface> audioBusInterface;
    std::weak_ptr<AudioTrackContainer> source;

    std::vector<Channel> channels;                  ///< of the current table
    std::unique_ptr<Table> current;
    std::vector<std::unique_ptr<Table>> retired;
    std::uint64_t lastSerial = 0;
    int maxFrames = defaultMaxFrames;

    std::shared_ptr<Adoption> adoption;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LinkAudioBusSends)
};

} // namespace audium
