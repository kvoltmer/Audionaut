//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

// The system header first: its names (Point, AudioBuffer) are JUCE's too,
// and a JuceHeader that opens the juce namespace would make them ambiguous.
#if defined (__APPLE__)
 #include <TargetConditionals.h>
 #if TARGET_OS_OSX
  #include <CoreAudio/CoreAudio.h>
 #endif
#endif

#include "CoreAudioDeviceLatency.h"

#include <vector>

namespace audium
{

#if JUCE_MAC

namespace
{
    bool hasOutputStreams (AudioObjectID device)
    {
        const AudioObjectPropertyAddress address { kAudioDevicePropertyStreams,
                                                   kAudioObjectPropertyScopeOutput,
                                                   kAudioObjectPropertyElementMain };
        UInt32 size = 0;
        return AudioObjectGetPropertyDataSize (device, &address, 0, nullptr, &size) == noErr && size > 0;
    }

    juce::String nameOf (AudioObjectID device)
    {
        const AudioObjectPropertyAddress address { kAudioObjectPropertyName,
                                                   kAudioObjectPropertyScopeGlobal,
                                                   kAudioObjectPropertyElementMain };
        CFStringRef name = nullptr;
        UInt32 size = sizeof (name);
        if (AudioObjectGetPropertyData (device, &address, 0, nullptr, &size, &name) != noErr || name == nullptr)
            return {};

        const auto result = juce::String::fromCFString (name);
        CFRelease (name);
        return result;
    }
}

std::optional<int> getCoreAudioOutputDeviceLatency (const juce::String& outputDeviceName)
{
    if (outputDeviceName.isEmpty())
        return {};

    const AudioObjectPropertyAddress devicesAddress { kAudioHardwarePropertyDevices,
                                                      kAudioObjectPropertyScopeGlobal,
                                                      kAudioObjectPropertyElementMain };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (kAudioObjectSystemObject, &devicesAddress, 0, nullptr, &size) != noErr || size == 0)
        return {};

    std::vector<AudioObjectID> devices (size / sizeof (AudioObjectID));
    if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &devicesAddress, 0, nullptr, &size, devices.data()) != noErr)
        return {};

    devices.resize (size / sizeof (AudioObjectID));

    for (const auto device : devices)
    {
        if (! hasOutputStreams (device) || nameOf (device) != outputDeviceName)
            continue;

        const AudioObjectPropertyAddress latencyAddress { kAudioDevicePropertyLatency,
                                                          kAudioObjectPropertyScopeOutput,
                                                          kAudioObjectPropertyElementMain };
        UInt32 latency = 0;
        UInt32 latencySize = sizeof (latency);
        if (AudioObjectGetPropertyData (device, &latencyAddress, 0, nullptr, &latencySize, &latency) != noErr)
            return {};

        return static_cast<int> (latency);
    }

    return {};
}

#else

std::optional<int> getCoreAudioOutputDeviceLatency (const juce::String&)
{
    return {};
}

#endif

} // namespace audium
