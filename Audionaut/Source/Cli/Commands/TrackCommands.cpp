//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Cli/Commands/Commands.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Cli/CommandSession.h"

#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/PlayList/PlayListContainer.h"

namespace audium {
namespace cli {

std::shared_ptr<AudioTrack> findTrackById (const AudioTrackContainer& tracks, int trackId)
{
    for (auto& track : tracks.getAudioTracks())
        if (track->getId() == trackId)
            return track;
    return nullptr;
}

int runRemoveTrack (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    auto trackValue = takeOptionValue (working, "--track");

    if (trackValue.isEmpty())
        return context.fail (exitUsage, "usage", "remove-track requires --track <id>");

    return runProjectEdit (working, context, "remove-track", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        auto track = findTrackById (trackContainer, trackValue.getIntValue());
        if (track == nullptr)
            return context.fail (exitFailure, "track_not_found",
                                 "no track with id " + trackValue.toStdString());

        auto removedId = track->getId();
        auto removedName = track->getAudioTrackName().toStdString();
        auto removedClips = static_cast<int> (track->getPlayListContainer()->getPlayListItems().size());

        if (! trackContainer.deleteAudioTrack (track))
            return context.fail (exitFailure, "remove_failed", "could not remove the track");

        outcome.log = "removed track " + juce::String (removedId) + " (\"" + removedName + "\")";
        outcome.result = { { "removedTrack", removedId },
                           { "name", removedName },
                           { "removedClips", removedClips },
                           { "remainingTracks",
                             static_cast<int> (trackContainer.getAudioTracks().size()) } };
        return exitOk;
    });
}

int runRemoveChannel (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    auto trackValue = takeOptionValue (working, "--track");
    auto channelValue = takeOptionValue (working, "--channel");

    if (trackValue.isEmpty() || channelValue.isEmpty())
        return context.fail (exitUsage, "usage", "remove-channel requires --track <id> and --channel <index>");

    return runProjectEdit (working, context, "remove-channel", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        auto track = findTrackById (trackContainer, trackValue.getIntValue());
        if (track == nullptr)
            return context.fail (exitFailure, "track_not_found",
                                 "no track with id " + trackValue.toStdString());

        auto numChannels = static_cast<int> (track->audioChannelContainer->objects.size());
        auto channelIndex = channelValue.getIntValue();
        if (channelIndex < 0 || channelIndex >= numChannels)
            return context.fail (exitUsage, "usage",
                                 "--channel must be 0.." + std::to_string (numChannels - 1));

        auto channel = track->audioChannelContainer->objects[(size_t) channelIndex];
        if (! track->deleteChannel (channel.get()))
            return context.fail (exitFailure, "remove_failed", "could not remove the channel");

        outcome.log = "removed channel " + juce::String (channelIndex) + " from track "
                      + juce::String (track->getId());
        outcome.result = { { "track", track->getId() },
                           { "removedChannel", channelIndex },
                           { "remainingChannels",
                             static_cast<int> (track->audioChannelContainer->objects.size()) } };
        return exitOk;
    });
}

int runTrackPan (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    auto trackValue = takeOptionValue (working, "--track");
    auto channelValue = takeOptionValue (working, "--channel");
    auto panValue = takeOptionValue (working, "--pan");

    if (trackValue.isEmpty() || panValue.isEmpty())
        return context.fail (exitUsage, "usage", "track-pan requires --track <id> and --pan <-1..1>");

    auto pan = panValue.getDoubleValue();
    if (pan < -1.0 || pan > 1.0 || ! panValue.containsAnyOf ("0123456789"))
        return context.fail (exitUsage, "usage", "--pan must be between -1 (left) and 1 (right)");

    return runProjectEdit (working, context, "track-pan", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        auto track = findTrackById (trackContainer, trackValue.getIntValue());
        if (track == nullptr)
            return context.fail (exitFailure, "track_not_found",
                                 "no track with id " + trackValue.toStdString());

        auto numChannels = static_cast<int> (track->audioChannelContainer->objects.size());
        if (numChannels == 0)
            return context.fail (exitFailure, "no_channels",
                                 "track " + trackValue.toStdString() + " has no audio channels");

        // one channel strip, or every strip of the track (a mono stem has one)
        if (channelValue.isNotEmpty()) {
            auto channel = channelValue.getIntValue();
            if (channel < 0 || channel >= numChannels)
                return context.fail (exitUsage, "usage",
                                     "--channel must be 0.." + std::to_string (numChannels - 1));
            track->setPan (static_cast<float> (pan), channel);
        }
        else {
            for (int channel = 0; channel < numChannels; ++channel)
                track->setPan (static_cast<float> (pan), channel);
        }

        auto pans = nlohmann::json::array();
        for (int channel = 0; channel < numChannels; ++channel)
            pans.push_back (track->getPan (channel));

        outcome.log = "pan set on track " + juce::String (track->getId());
        outcome.result = { { "track", track->getId() },
                           { "pans", pans } };
        return exitOk;
    });
}

int runTrackVolume (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    auto trackValue = takeOptionValue (working, "--track");
    auto channelValue = takeOptionValue (working, "--channel");
    auto gainValue = takeOptionValue (working, "--gain");
    const auto inDecibels = working.removeOptionIfFound ("--db");
    const auto relative = working.removeOptionIfFound ("--relative");

    if (gainValue.isEmpty())
        return context.fail (exitUsage, "usage", "track-volume requires --gain <value>");
    if (channelValue.isNotEmpty() && trackValue.isEmpty())
        return context.fail (exitUsage, "usage", "--channel needs --track <id>");

    const auto gain = gainValue.getDoubleValue();
    if (! gainValue.containsAnyOf ("0123456789") || ! std::isfinite (gain))
        return context.fail (exitUsage, "usage", "--gain must be a number");
    if (! inDecibels && gain < 0.0)
        return context.fail (exitUsage, "usage", "--gain must be a linear gain from 0 (1 = unity), or decibels with --db");

    // linear in the project: what a strip is set to, or what it is multiplied by
    const auto linear = static_cast<float> (inDecibels ? std::pow (10.0, gain / 20.0) : gain);

    return runProjectEdit (working, context, "track-volume", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        // one track, or all of them
        std::vector<std::shared_ptr<AudioTrack>> tracks;
        if (trackValue.isNotEmpty()) {
            auto track = findTrackById (trackContainer, trackValue.getIntValue());
            if (track == nullptr)
                return context.fail (exitFailure, "track_not_found",
                                     "no track with id " + trackValue.toStdString());
            if (track->audioChannelContainer->objects.empty())
                return context.fail (exitFailure, "no_channels",
                                     "track " + trackValue.toStdString() + " has no audio channels");
            tracks.push_back (track);
        }
        else {
            for (int index = 0; index < trackContainer.getNumItems(); ++index)
                tracks.push_back (trackContainer.getAudioTrack (index));
        }

        // one channel strip of the track, or every strip
        auto onlyChannel = -1;
        if (channelValue.isNotEmpty()) {
            const auto numChannels = static_cast<int> (tracks.front()->audioChannelContainer->objects.size());
            onlyChannel = channelValue.getIntValue();
            if (onlyChannel < 0 || onlyChannel >= numChannels)
                return context.fail (exitUsage, "usage",
                                     "--channel must be 0.." + std::to_string (numChannels - 1));
        }

        auto numStrips = 0;
        auto changed = nlohmann::json::array();
        for (auto& track : tracks) {
            const auto numChannels = static_cast<int> (track->audioChannelContainer->objects.size());

            auto gains = nlohmann::json::array();
            for (int channel = 0; channel < numChannels; ++channel) {
                if (onlyChannel < 0 || channel == onlyChannel) {
                    track->setGain (relative ? track->getGain (channel) * linear : linear, channel);
                    ++numStrips;
                }
                gains.push_back (track->getGain (channel));
            }
            changed.push_back ({ { "track", track->getId() },
                                 { "gains", gains } });
        }

        outcome.log = "volume set on " + juce::String (numStrips) + " channel strip(s)";
        outcome.result = { { "tracks", changed } };
        return exitOk;
    });
}

} // namespace cli
} // namespace audium
