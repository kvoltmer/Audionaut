//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#pragma once

#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace audium
{

/**
 * @struct AudioChannelData
 * @brief Represents the data for an audio channel, including visual and audio properties.
 *
 * This structure holds information about an audio channel's height, gain, pan, mute, and solo states.
 * It also provides serialization and deserialization methods for JSON conversion.
 */
class AudioChannelData
{
public:
    
    int height  = 100;   ///< The height of the audio channel in pixels.
    float gain  = 1.0f;  ///< The gain level of the audio channel (default is 1.0f).
    float pan   = 0.f;   ///< The pan position of the audio channel (-1.0f for left, 1.0f for right).
    bool mute   = false; ///< Indicates whether the audio channel is muted.
    bool solo   = false; ///< Indicates whether the audio channel is in solo mode.
    bool record = false; ///< Indicates whether the audio channel is in record mode.
    bool monitor = false; ///< Indicates whether the audio channel is in monitor mode.
    int channelNumber = -1; /// The  channel number of the audio track.
    int trackId = -1; /// The audio track id.
    int inputChannel = -1; ///< Hardware input channel feeding this channel (-1 = default: track-local channel number).
    int outputChannel = -1; ///< Hardware output channel this channel routes to (-1 = Main stereo mix, internalOnly = nowhere but the tracks that take it as input).
    int inputTrack = -1; ///< The track this channel takes its input from instead of a hardware input (-1 = none: inputChannel applies). A position in the track list.
    int inputTrackChannel = 0; ///< With inputTrack: that track's channel (post-insert, post-fader, before the pan), or trackOutputLeft / trackOutputRight.

    static constexpr int mainOutput = -1;       ///< outputChannel: the Main stereo mix.
    static constexpr int internalOnly = -2;     ///< outputChannel: out of the mix and of every device output; the channel is still heard by the tracks that take it as input.
    static constexpr int trackOutputLeft = -1;  ///< inputTrackChannel: the left side of the track's stereo output.
    static constexpr int trackOutputRight = -2; ///< inputTrackChannel: the right side of the track's stereo output.

    /// Whether the channel goes into the Main mix.
    bool isRoutedToMain() const noexcept { return outputChannel == mainOutput; }

    /// Whether the channel goes to a hardware output of its own.
    bool isDirectOut() const noexcept { return outputChannel >= 0; }

    /// Whether another track feeds the channel instead of a hardware input.
    bool hasTrackInput() const noexcept { return inputTrack >= 0; }

    /**
     * @brief Resolves the hardware input channel that feeds a channel.
     * @return The explicit inputChannel if set, otherwise the track-local channelNumber (legacy behavior).
     */
    static int effectiveInputChannel(const AudioChannelData& data) noexcept {
        return data.inputChannel >= 0 ? data.inputChannel : data.channelNumber;
    }

    bool operator== (const AudioChannelData&) const noexcept = default;
};

/**
 * @brief Serializes an AudioChannelData object to JSON.
 * @param j The JSON object to populate.
 * @param data The AudioChannelData object to serialize.
 */
inline void to_json(json& j, const AudioChannelData& data) {
    j = json{   {"height", data.height},
        {"gain", data.gain},
        {"pan", data.pan},
        {"mute", data.mute},
        {"solo", data.solo},
        {"record", data.record},
        {"monitor", data.monitor},
        {"input_channel", data.inputChannel},
        {"output_channel", data.outputChannel}
    };

    // only where a track feeds the channel: a project without one stays as it was
    if (data.hasTrackInput()) {
        j["input_track"] = data.inputTrack;
        j["input_track_channel"] = data.inputTrackChannel;
    }
}

/**
 * @brief Deserializes a JSON object to an AudioChannelData object.
 * @param j The JSON object to deserialize.
 * @param data The AudioChannelData object to populate.
 */
inline void from_json(const json& j, AudioChannelData& data) {
    
    if (j.contains("height"))
        data.height = j.at("height").get<int>();
    
    if (j.contains("gain"))
    
        data.gain = j.at("gain").get<float>();
    if (j.contains("pan"))
        data.pan = j.at("pan").get<float>();
    
    if (j.contains("mute"))
        data.mute = j.at("mute").get<bool>();
    
    if (j.contains("solo"))
        data.solo = j.at("solo").get<bool>();
    
    if (j.contains("record"))
        data.record = j.at("record").get<bool>();
    
    if (j.contains("monitor"))
        data.monitor = j.at("monitor").get<bool>();

    if (j.contains("input_channel"))
        data.inputChannel = j.at("input_channel").get<int>();

    if (j.contains("output_channel"))
        data.outputChannel = j.at("output_channel").get<int>();

    // absent means no track input: a channel read into again (undo) drops the one it had
    data.inputTrack = j.contains("input_track") ? j.at("input_track").get<int>() : -1;
    data.inputTrackChannel = j.contains("input_track_channel") ? j.at("input_track_channel").get<int>() : 0;

}

} // namespace audium
