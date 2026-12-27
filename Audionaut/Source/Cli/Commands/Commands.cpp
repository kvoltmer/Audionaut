//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

#include "Cli/Commands/Commands.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>

#include "Cli/AgentProtocol.h"
#include "Cli/CommandSession.h"
#include "Engine/AudiumEngine.h"
#include "Engine/Project/ProjectFileStore.h"
#include "Engine/Group/AudioTrackContainer.h"
#include "Engine/Group/AudioTrack.h"
#include "Engine/Region/AudioRegion.h"
#include "Engine/Provider/TempoProvider.h"

namespace audium {
namespace cli {

bool parseMusicalPosition (const juce::String& value,
                           const juce::String& unit,
                           const TempoProvider& tempoProvider,
                           double& outClocks,
                           std::string& error)
{
    const auto numeric = value.getDoubleValue();

    if (unit == "bars")
        outClocks = (numeric - 1.0) * clocksPerBar;
    else if (unit == "beats")
        outClocks = (numeric - 1.0) * clocksPerBeat;
    else if (unit == "seconds")
        outClocks = tempoProvider.secondsToClocks (numeric);
    else if (unit == "clocks")
        outClocks = numeric;
    else {
        error = "--unit must be bars, beats, seconds or clocks";
        return false;
    }

    if (outClocks < 0.0) {
        error = "position is before the start of the timeline";
        return false;
    }

    return true;
}

bool musicalDurationToClocks (const juce::String& value,
                              const juce::String& unit,
                              const TempoProvider& tempoProvider,
                              double& outClocks,
                              std::string& error)
{
    const auto numeric = value.getDoubleValue();

    if (unit == "bars")
        outClocks = numeric * clocksPerBar;
    else if (unit == "beats")
        outClocks = numeric * clocksPerBeat;
    else if (unit == "seconds")
        outClocks = tempoProvider.secondsToClocks (numeric);
    else if (unit == "clocks")
        outClocks = numeric;
    else {
        error = "--unit must be bars, beats, seconds or clocks";
        return false;
    }

    return true;
}

bool parseMusicalDuration (const juce::String& value,
                           const juce::String& unit,
                           const TempoProvider& tempoProvider,
                           double& outClocks,
                           std::string& error)
{
    if (! musicalDurationToClocks (value, unit, tempoProvider, outClocks, error))
        return false;

    if (outClocks <= 0.0) {
        error = "duration must be positive";
        return false;
    }

    return true;
}

bool isIndexValue (const juce::String& value)
{
    return value.isNotEmpty() && value.containsOnly ("0123456789");
}

bool isSwitchValue (const juce::String& value)
{
    return value.isEmpty() || value == "on" || value == "off";
}

bool parseNumericOption (const juce::String& option,
                         const juce::String& value,
                         double minimum,
                         bool exclusive,
                         double& outValue,
                         std::string& error)
{
    // getDoubleValue() reads "abc" (or a bare "--start" with no value) as 0,
    // which would pass for a legitimate zero; and a plain decimal only:
    // strtod would also read hex ("0x10" = 16), which no verb documents
    const auto text = value.trim();
    if (text.isEmpty() || ! text.containsOnly ("0123456789+-.eE")) {
        error = option.toStdString() + " must be a number";
        return false;
    }

    errno = 0;
    char* parseEnd = nullptr;
    outValue = std::strtod (text.toRawUTF8(), &parseEnd);

    if (parseEnd == text.toRawUTF8() || *parseEnd != '\0' || errno == ERANGE) {
        error = option.toStdString() + " must be a number";
        return false;
    }

    if (! std::isfinite (outValue) || (exclusive ? outValue <= minimum : outValue < minimum)) {
        error = option.toStdString()
                + (minimum == 0.0 ? (exclusive ? " must be positive" : " must not be negative")
                                  : (exclusive ? " must be greater than " : " must be at least ")
                                        + juce::String (minimum).toStdString());
        return false;
    }

    return true;
}

std::vector<std::pair<std::shared_ptr<AudioTrack>, std::shared_ptr<AudioRegion>>>
findRegionsByName (const AudioTrackContainer& tracks, const juce::String& name, int trackId)
{
    std::vector<std::pair<std::shared_ptr<AudioTrack>, std::shared_ptr<AudioRegion>>> matches;

    for (auto& track : tracks.getAudioTracks()) {
        if (trackId >= 0 && track->getId() != trackId)
            continue;
        for (auto& region : track->getRegions())
            if (region->getName() == name)
                matches.emplace_back (track, region);
    }

    return matches;
}

juce::StringArray getPlainArguments (const juce::ArgumentList& args)
{
    juce::StringArray plain;

    // arguments[0] is the command word itself
    for (int i = 1; i < args.arguments.size(); ++i)
        if (! args.arguments.getReference (i).isOption())
            plain.add (args.arguments.getReference (i).text);

    return plain;
}

juce::String takeOptionValue (juce::ArgumentList& args,
                              juce::StringRef option,
                              const juce::String& defaultValue)
{
    auto index = args.indexOfOption (option);
    if (index < 0)
        return defaultValue;

    auto& argument = args.arguments.getReference (index);

    if (argument.isLongOption()) {
        auto inlineValue = argument.getLongOptionValue();
        if (inlineValue.isNotEmpty()) {
            args.arguments.remove (index);
            return inlineValue;
        }
    }

    if (index + 1 < args.arguments.size()) {
        auto& next = args.arguments.getReference (index + 1);
        // isOption() is true for any leading dash, which would swallow
        // negative numeric values ("--gain -6"); let those through
        bool negativeNumber = next.text.length() > 1 && next.text[0] == '-'
                              && (juce::CharacterFunctions::isDigit (next.text[1])
                                  || next.text[1] == '.');
        if (! next.isOption() || negativeNumber) {
            auto value = next.text;
            args.arguments.removeRange (index, 2);
            return value;
        }
    }

    args.arguments.remove (index);
    return {};
}

namespace {

/** Set while a host resolves a client's relative paths - see ScopedWorkingDirectory. */
juce::File& overriddenWorkingDirectory()
{
    static juce::File directory;
    return directory;
}

} // namespace

ScopedWorkingDirectory::ScopedWorkingDirectory (const juce::File& directory)
{
    if (directory.isDirectory())
        overriddenWorkingDirectory() = directory;
}

ScopedWorkingDirectory::~ScopedWorkingDirectory()
{
    overriddenWorkingDirectory() = juce::File();
}

juce::File workingDirectory()
{
    // A hosted verb was typed somewhere else entirely; its relative paths mean
    // nothing against ours (the sandboxed app runs from its own container).
    if (overriddenWorkingDirectory() != juce::File())
        return overriddenWorkingDirectory();

    auto pwd = juce::SystemStats::getEnvironmentVariable ("PWD", {});
    if (pwd.isNotEmpty() && juce::File::isAbsolutePath (pwd)) {
        juce::File dir (pwd);
        if (dir.isDirectory())
            return dir;
    }
    return juce::File::getCurrentWorkingDirectory();
}

juce::File resolveProjectFile (const juce::ArgumentList& args, int argumentIndex)
{
    auto plain = getPlainArguments (args);
    if (argumentIndex >= plain.size())
        return {};

    auto file = workingDirectory().getChildFile (plain[argumentIndex]);

    // the .audium document package: point at the Project.json inside it
    if (ProjectFileStore::isValidProjectStructure (file))
        return file.getChildFile (ProjectFileStore::projectFileName);

    // a project file given directly (Project.json, or a legacy single-file .audium)
    if (ProjectFileStore::isJsonProjectFile (file))
        return file;

    // The document the app has open and never saved: its package has no
    // project file, and only the app can answer for it. Inside the app that
    // is the document this verb was lent; outside, the marker says so and the
    // verb is handed over before anything looks for the file.
    if (isHostedExecution()) {
        const auto hostedPackage = agent::projectPackageFor (hostedProjectFile());

        // by its path, or by our own marker in it when the client spelled the
        // path another way (through a symlink)
        if (file == hostedPackage)
            return hostedProjectFile();

        if (file.isDirectory())
            if (const auto marker = agent::readHostMarker (file); marker.has_value() && marker->project == hostedPackage)
                return hostedProjectFile();
    }
    else if (agent::isHeldUnsavedPackage (file)) {
        return agent::unsavedDocumentFileIn (file);
    }

    return {};
}

int runProjectEdit (const juce::ArgumentList& args,
                    CliContext& context,
                    const std::string& verb,
                    const std::function<int (ProjectSession& session, EditOutcome& outcome)>& edit)
{
    auto projectFile = resolveProjectFile (args);
    if (projectFile == juce::File())
        return context.fail (exitUsage, "usage", verb + " requires an existing <project.audium>");

    ScopedCoutToStderr guard (context.json);
    int openFailure = exitFailure;
    auto session = openProjectSession (projectFile, CommandAccess::mutating, context, openFailure);
    if (! session)
        return openFailure;

    EditOutcome outcome;
    if (auto code = edit (session, outcome); code != exitOk)
        return code;

    std::string error;
    if (! session.commit (error))
        return context.fail (exitFailure, "save_failed", error.empty() ? "failed to save project" : error);

    context.log (outcome.log);
    return context.ok (outcome.result);
}

} // namespace cli
} // namespace audium
