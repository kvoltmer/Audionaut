//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <JuceHeader.h>

#include <optional>

namespace audium
{

/**
    The latency of a CoreAudio output device itself, in samples: what lies
    between the output time CoreAudio stamps a block with and the device's
    output.

    An audio device reports one output latency, which on CoreAudio is the sum
    of the buffer, the safety offset, this figure and the latency of the
    device's stream. For the moment a block is heard only this figure counts
    once the block's output time is known: the buffer and the safety offset
    are behind that time, and so is the stream's latency (measured on built-in
    speakers that report 27 ms of it: a click leaves them at the output time
    plus the device latency, as it does for Link's own reference players).

    @return nothing if no output device has this name, or off macOS.
*/
std::optional<int> getCoreAudioOutputDeviceLatency (const juce::String& outputDeviceName);

} // namespace audium
