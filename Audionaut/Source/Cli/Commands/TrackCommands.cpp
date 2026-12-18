//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include <cmath>
#include <iostream>

#include "Cli/Commands/Commands.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Cli/CommandSession.h"

#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Channel/AudioChannel.h"
#include "Engine/PlayList/PlayListContainer.h"
#include "Engine/PlayList/PlayListScheduler.h"
#include "Engine/Playback/PlaybackDefines.h"
#include "Engine/Provider/TempoProvider.h"
#include "Engine/Undo/UndoableEdit.h"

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

/** Reads a --gain value, linear or (with --db) decibels, into a linear gain. */
static bool parseGain (const juce::String& gainValue, bool inDecibels, float& linear, std::string& error)
{
    const auto gain = gainValue.getDoubleValue();
    if (! gainValue.containsAnyOf ("0123456789") || ! std::isfinite (gain)) {
        error = "--gain must be a number";
        return false;
    }
    if (! inDecibels && gain < 0.0) {
        error = "--gain must be a linear gain from 0 (1 = unity), or decibels with --db";
        return false;
    }

    linear = static_cast<float> (inDecibels ? std::pow (10.0, gain / 20.0) : gain);
    return true;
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

    // linear in the project: what a strip is set to, or what it is multiplied by
    auto linear = 0.0f;
    std::string gainError;
    if (! parseGain (gainValue, inDecibels, linear, gainError))
        return context.fail (exitUsage, "usage", gainError);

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

int runSetMainGain (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    auto gainValue = takeOptionValue (working, "--gain");
    const auto inDecibels = working.removeOptionIfFound ("--db");
    const auto relative = working.removeOptionIfFound ("--relative");

    if (gainValue.isEmpty())
        return context.fail (exitUsage, "usage", "set-main-gain requires --gain <value>");

    auto linear = 0.0f;
    std::string gainError;
    if (! parseGain (gainValue, inDecibels, linear, gainError))
        return context.fail (exitUsage, "usage", gainError);

    return runProjectEdit (working, context, "set-main-gain", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        // the top of the main fader; a hair above it is the rounding of a value given in decibels
        constexpr auto maxDecibels = 12.0f;
        const auto maxGain = juce::Decibels::decibelsToGain (maxDecibels);

        const auto gain = relative ? trackContainer.getMasterGain() * linear : linear;
        if (! std::isfinite (gain) || gain > maxGain * 1.0001f)
            return context.fail (exitUsage, "usage",
                                 "the main mix's gain goes up to +12 dB (linear "
                                     + juce::String (maxGain, 2).toStdString() + ")");

        trackContainer.setMasterGain (juce::jmin (gain, maxGain));

        outcome.log = "main gain set";
        outcome.result = { { "mainGain", trackContainer.getMasterGain() } };
        return exitOk;
    });
}

int runSetTempo (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    auto bpmValue = takeOptionValue (working, "--bpm");

    if (bpmValue.isEmpty())
        return context.fail (exitUsage, "usage", "set-tempo requires --bpm <30..999>");

    // the range of the tempo field in the app's header
    auto bpm = 0.0;
    std::string error;
    if (! parseNumericOption ("--bpm", bpmValue, 30.0, false, bpm, error) || bpm > 999.0)
        return context.fail (exitUsage, "usage", "--bpm must be between 30 and 999");

    return runProjectEdit (working, context, "set-tempo", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto tempoProvider = session->getAudioTrackContainer()->getTempoProvider();

        const auto previous = tempoProvider->getTempo();
        tempoProvider->setTempo (bpm);

        outcome.log = "tempo set to " + juce::String (tempoProvider->getTempo(), 2) + " bpm";
        outcome.result = { { "tempoBpm", tempoProvider->getTempo() },
                           { "previousTempoBpm", previous } };
        return exitOk;
    });
}

/** Starts the transport the way the play button does: a transport armed for recording starts its take
    with it, as one undo step. */
static void startTransport (ProjectSession& session)
{
    auto scheduler = session->getPlayListScheduler();
    if (scheduler->isPlaying())
        return;

    if (scheduler->isRecordingArmed())
        applyAsUndoableEdit (*session->getAudioTrackContainer(),
                             [&scheduler] { scheduler->startRecording(); return true; },
                             "Record", false);
    scheduler->startPlaying();
}

int runTransport (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    const auto moves = working.containsOption ("--to");
    auto toValue = takeOptionValue (working, "--to");
    auto unit = takeOptionValue (working, "--unit", "bars");
    const auto play = working.removeOptionIfFound ("--play");
    const auto stop = working.removeOptionIfFound ("--stop");
    const auto record = working.removeOptionIfFound ("--record");

    if (moves && (! toValue.containsAnyOf ("0123456789") || ! std::isfinite (toValue.getDoubleValue())))
        return context.fail (exitUsage, "usage", "--to must be a timeline position");
    if (play + stop + record > 1)
        return context.fail (exitUsage, "usage", "--play, --stop and --record exclude each other");

    auto projectFile = resolveProjectFile (working);
    if (projectFile == juce::File())
        return context.fail (exitUsage, "usage", "transport requires an existing <project.audium>");

    // The transport is no part of the document. In the app the verb works the
    // live one, as the timeline ruler and the transport buttons do: no copy to
    // edit, nothing to apply. A project file keeps the position, so there a
    // move is saved like an edit - and there is nothing to play.
    const auto live = isHostedExecution();

    if ((play || stop || record) && ! live)
        return context.fail (exitFailure, "not_open",
                             "--play, --stop and --record need the project open in Audionaut");

    ScopedCoutToStderr guard (context.json);
    int openFailure = exitFailure;
    auto session = openProjectSession (projectFile,
                                       moves && ! live ? CommandAccess::mutating : CommandAccess::readOnly,
                                       context, openFailure);
    if (! session)
        return openFailure;

    auto scheduler = session->getPlayListScheduler();
    auto tempoProvider = session->getAudioTrackContainer()->getTempoProvider();

    // asked before anything moves: a refused record leaves the transport where it was
    if (record && ! scheduler->anyTrackRecordEnabled())
        return context.fail (exitFailure, "nothing_record_enabled",
                             "no channel is record-enabled; switch on a channel's record button in Audionaut first");

    if (moves) {
        double positionClocks = 0.0;
        std::string error;
        if (! parseMusicalPosition (toValue, unit, *tempoProvider, positionClocks, error))
            return context.fail (exitUsage, "usage", error);

        // while it plays, this is where the next start begins - the playhead runs on
        scheduler->setAbsoluteStartPosition (positionClocks, audium::clocks);

        if (! live) {
            if (! session.commit (error))
                return context.fail (exitFailure, "save_failed", error.empty() ? "failed to save project" : error);
        }
    }

    // The audio thread takes a start or a stop up with its next block, so the
    // result says what was asked for rather than what the transport does yet.
    auto playing = live && scheduler->isPlaying();

    if (play) {
        startTransport (session);
        playing = true;
    }
    else if (stop) {
        scheduler->stopPlaying(); // ends a take as well
        playing = false;
    }
    else if (record) {
        // what the record button does: arm, then punch in on a running transport or start one
        scheduler->setRecordingArmed (true);
        if (! scheduler->isPlaying())
            startTransport (session);
        else if (! scheduler->isRecording())
            scheduler->startRecording();
        playing = true;
    }

    const auto startClocks = scheduler->getAbsoluteStartPosition (audium::clocks);
    const auto playheadClocks = scheduler->getAbsolutePosition (audium::clocks);

    const nlohmann::json result = { { "positionSeconds", tempoProvider->clocksToSeconds (startClocks) },
                                    { "positionBars", TempoProvider::clocksToBars (startClocks) + 1.0 },
                                    { "playheadSeconds", tempoProvider->clocksToSeconds (playheadClocks) },
                                    { "playing", playing },
                                    { "recording", scheduler->isRecording() },
                                    { "recordArmed", scheduler->isRecordingArmed() } };

    if (moves)
        context.log ("transport set to " + juce::String (tempoProvider->clocksToSeconds (startClocks), 3) + " s");
    if (play || stop || record)
        context.log (play ? "transport started" : stop ? "transport stopped" : "recording started");

    if (context.json)
        return context.ok (result);

    std::cout << result.dump (2) << std::endl;
    return exitOk;
}

int runCreateTrack (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    const auto hasName = working.containsOption ("--name");
    auto channelsValue = takeOptionValue (working, "--channels", "2");
    auto name = takeOptionValue (working, "--name").trim();

    if (! isIndexValue (channelsValue) || channelsValue.getIntValue() < 1)
        return context.fail (exitUsage, "usage", "--channels must be at least 1");
    if (hasName && name.isEmpty())
        return context.fail (exitUsage, "usage", "--name must not be empty");

    const auto numChannels = channelsValue.getIntValue();

    return runProjectEdit (working, context, "create-track", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        // asked first: a track that hits the limit would stop short of its channels without a word
        const auto free = MAX_AUDIO_CHANNELS - trackContainer.getNumAudioTrackChannels();
        if (numChannels > free)
            return context.fail (exitFailure, "too_many_channels",
                                 "a project holds " + std::to_string (MAX_AUDIO_CHANNELS)
                                     + " channels and " + std::to_string (juce::jmax (0, free))
                                     + " are free");

        // what the Create Audio Track dialog does; without a name the track becomes "Track N"
        auto track = trackContainer.createNewAudioTrack (name);
        track->getViewState().setColour (trackContainer.getNewAudioTrackColour());
        track->ensureNumChannels (numChannels);

        outcome.log = "created track " + juce::String (track->getId()) + " (\"" + track->getAudioTrackName() + "\")";
        outcome.result = { { "track", track->getId() },
                           { "name", track->getAudioTrackName().toStdString() },
                           { "numChannels", track->getNumAudioTrackChannels() } };
        return exitOk;
    });
}

int runSetTrack (const juce::ArgumentList& args, CliContext& context)
{
    auto working = args;
    const auto hasName = working.containsOption ("--name");
    auto trackValue = takeOptionValue (working, "--track");
    auto channelValue = takeOptionValue (working, "--channel");
    auto name = takeOptionValue (working, "--name").trim();
    auto colourValue = takeOptionValue (working, "--colour").trim();
    auto muteValue = takeOptionValue (working, "--mute");
    auto soloValue = takeOptionValue (working, "--solo");

    if (! isIndexValue (trackValue))
        return context.fail (exitUsage, "usage", "set-track requires --track <id>");
    if (! hasName && colourValue.isEmpty() && muteValue.isEmpty() && soloValue.isEmpty())
        return context.fail (exitUsage, "usage",
                             "set-track requires at least one of --name, --colour, --mute, --solo");
    if (hasName && name.isEmpty())
        return context.fail (exitUsage, "usage", "--name must not be empty");
    if (! isSwitchValue (muteValue) || ! isSwitchValue (soloValue))
        return context.fail (exitUsage, "usage", "--mute and --solo take on or off");
    if (channelValue.isNotEmpty() && muteValue.isEmpty() && soloValue.isEmpty())
        return context.fail (exitUsage, "usage", "--channel picks the strip for --mute or --solo");
    if (channelValue.isNotEmpty() && ! isIndexValue (channelValue))
        return context.fail (exitUsage, "usage", "--channel must be a channel index (0-based)");

    // RRGGBB, with or without the leading #
    const auto colourDigits = colourValue.trimCharactersAtStart ("#");
    if (colourValue.isNotEmpty()
        && (colourDigits.length() != 6 || ! colourDigits.containsOnly ("0123456789abcdefABCDEF")))
        return context.fail (exitUsage, "usage", "--colour must be RRGGBB (hex), e.g. ff8800");

    return runProjectEdit (working, context, "set-track", [&] (ProjectSession& session, EditOutcome& outcome)
    {
        auto& trackContainer = *session->getAudioTrackContainer();

        auto track = findTrackById (trackContainer, trackValue.getIntValue());
        if (track == nullptr)
            return context.fail (exitFailure, "track_not_found",
                                 "no track with id " + trackValue.toStdString());

        const auto numChannels = track->getNumAudioTrackChannels();

        // mute and solo belong to the channel strips: one of them, or every strip of the track
        if (muteValue.isNotEmpty() || soloValue.isNotEmpty()) {
            if (numChannels == 0)
                return context.fail (exitFailure, "no_channels",
                                     "track " + trackValue.toStdString() + " has no audio channels");

            auto onlyChannel = -1;
            if (channelValue.isNotEmpty()) {
                onlyChannel = channelValue.getIntValue();
                if (onlyChannel >= numChannels)
                    return context.fail (exitUsage, "usage",
                                         "--channel must be 0.." + std::to_string (numChannels - 1));
            }

            for (int channel = 0; channel < numChannels; ++channel) {
                if (onlyChannel >= 0 && channel != onlyChannel)
                    continue;
                if (muteValue.isNotEmpty())
                    track->setMute (muteValue == "on", channel);
                if (soloValue.isNotEmpty())
                    track->setSolo (soloValue == "on", channel);
            }
        }

        if (hasName)
            track->setAudioTrackName (name);
        if (colourValue.isNotEmpty())
            track->getViewState().setColour (juce::Colour::fromString ("ff" + colourDigits));

        auto channels = nlohmann::json::array();
        for (int channel = 0; channel < numChannels; ++channel)
            channels.push_back ({ { "mute", track->getMute (channel) },
                                  { "solo", track->getSolo (channel) } });

        outcome.log = "track " + juce::String (track->getId()) + " set";
        outcome.result = { { "track", track->getId() },
                           { "name", track->getAudioTrackName().toStdString() },
                           { "colour", track->getViewState().getColour().toDisplayString (false).toLowerCase().toStdString() },
                           { "channels", channels } };
        return exitOk;
    });
}

} // namespace cli
} // namespace audium
