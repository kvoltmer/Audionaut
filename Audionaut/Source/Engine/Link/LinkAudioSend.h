//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include "LinkLibrary.h"

#include <cmath>
#include <cstdint>
#include <string>

namespace audium
{

/**
    One audio channel this engine offers to the Link session: a named Link
    Audio sink and the conversion of a rendered stereo block into what it
    takes (interleaved 16-bit samples).

    The channel is announced for as long as the object lives and Link Audio
    is on. Nothing is converted or sent while no peer listens to it: the
    sink then hands out no buffer, and send() returns at once.
*/
class LinkAudioSend
{
public:
    static constexpr int numChannels = 2;

    /// A sink has to be given a size before the device is known; prepare() raises it.
    static constexpr int initialMaxFrames = 4096;

    /// @param maxFramesPerBlock the longest block send() will be given, as far as it is known; prepare() raises it
    LinkAudioSend (ableton::LinkAudio& link, std::string channelName, int maxFramesPerBlock = initialMaxFrames) :
        sink (link, std::move (channelName), static_cast<size_t> (juce::jmax (1, maxFramesPerBlock) * numChannels))
    {
    }

    /** The channel under another name; a listener stays connected. Not the audio thread. */
    void setName (std::string channelName) { sink.setName (std::move (channelName)); }

    /** The longest block send() will be given. Any thread, real-time safe. */
    void prepare (int maxFramesPerBlock) noexcept
    {
        if (maxFramesPerBlock > 0)
            sink.requestMaxNumSamples (static_cast<size_t> (maxFramesPerBlock * numChannels));
    }

    /**
        Sends one block: the first two channels of the block as left and
        right (a one-channel block on both sides). Audio thread.

        The session state, the beat at the block's first sample and the
        quantum have to be the ones the block was rendered with: a receiver
        places the audio on its own beat grid by them.

        @return whether the block went out: false while nobody listens, for
                an empty block, or for one longer than the sink's buffers
                (which grow for the blocks after it).
    */
    template <typename SessionState>
    bool send (const juce::dsp::AudioBlock<const float>& block,
               const SessionState& sessionState,
               double beatsAtBlockBegin,
               double quantum,
               double sampleRate) noexcept
    {
        const auto numFrames = block.getNumSamples();
        if (numFrames == 0 || block.getNumChannels() == 0 || sampleRate <= 0.0)
            return false;

        ableton::LinkAudioSink::BufferHandle buffer (sink);
        if (! buffer)
            return false;

        if (buffer.maxNumSamples < numFrames * static_cast<size_t> (numChannels))
        {
            // a device handing over more than it announced: the buffers
            // after this one are large enough
            sink.requestMaxNumSamples (numFrames * static_cast<size_t> (numChannels));
            return false;
        }

        const auto* left = block.getChannelPointer (0);
        const auto* right = block.getNumChannels() > 1 ? block.getChannelPointer (1) : left;
        interleaveToInt16 (left, right, buffer.samples, numFrames);

        return buffer.commit (sessionState,
                              beatsAtBlockBegin,
                              quantum,
                              numFrames,
                              static_cast<size_t> (numChannels),
                              static_cast<uint32_t> (std::lround (sampleRate)));
    }

    /**
        Full scale float to 16 bit, clipped: 1.0 and above is 32767, -1.0 and
        below -32768. A NaN becomes silence.
    */
    static int16_t toInt16 (float sample) noexcept
    {
        const auto scaled = sample * 32768.0f;
        if (scaled >= 32767.0f)
            return 32767;
        if (scaled > -32768.0f)
            return static_cast<int16_t> (std::lrintf (scaled));
        return scaled <= -32768.0f ? static_cast<int16_t> (-32768) : static_cast<int16_t> (0);   // the last is the NaN
    }

    /** Two channels into numFrames interleaved 16-bit frames (out holds 2 * numFrames samples). */
    static void interleaveToInt16 (const float* left, const float* right, int16_t* out, size_t numFrames) noexcept
    {
        for (size_t i = 0; i < numFrames; ++i)
        {
            out[2 * i] = toInt16 (left[i]);
            out[2 * i + 1] = toInt16 (right[i]);
        }
    }

private:
    ableton::LinkAudioSink sink;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LinkAudioSend)
};

} // namespace audium
