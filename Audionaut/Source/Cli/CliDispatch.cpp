//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

// before any JUCE header: MacTypes' Point/Component names clash with juce's
// once the JUCE declarations are visible (same pattern as Preferences.cpp)
#if __APPLE__
 #include <CoreFoundation/CoreFoundation.h>
#endif

#include "Cli/CliDispatch.h"
#include "Cli/Commands/Commands.h"

#include "Cli/AgentClient.h"
#include "Cli/CommandSession.h"
#include "Application/UsageAnalytics.h"
#include "Util/Preferences.h"

namespace audium {
namespace cli {

namespace {

#if JUCE_MAC
/**
 * The GUI app is sandboxed on macOS: its preferences - the analytics consent
 * among them - live in its container, invisible to a plain console process
 * through the normal CFPreferences domains. Mirror the consent (and the
 * client id, so the install counts as one) from the container plist into the
 * CLI's own domain; a consent change in the app then governs the CLI from
 * its next invocation.
 */
void mirrorAnalyticsConsentFromAppContainer (Preferences& preferences)
{
    const auto containerDomain =
        juce::File ("~/Library/Containers/com.voltmer-systems.audionaut"
                    "/Data/Library/Preferences/com.voltmer-systems.audionaut").getFullPathName();

    auto copyKey = [&containerDomain] (const char* key) {
        std::string result;
        CFStringRef keyRef = juce::String (key).toCFString();
        CFStringRef appRef = containerDomain.toCFString();
        if (auto value = ::CFPreferencesCopyValue (keyRef, appRef,
                                                   CFSTR ("kCFPreferencesCurrentUser"),
                                                   CFSTR ("kCFPreferencesAnyHost"))) {
            if (::CFGetTypeID (value) == ::CFStringGetTypeID())
                result = juce::String::fromCFString ((CFStringRef) value).toStdString();
            ::CFRelease (value);
        }
        ::CFRelease (appRef);
        ::CFRelease (keyRef);
        return result;
    };

    if (auto consent = copyKey (PreferenceKeys::usageStatsEnabled); ! consent.empty())
        preferences.setValue (PreferenceKeys::usageStatsEnabled, consent);

    if (auto clientId = copyKey (PreferenceKeys::analyticsClientId);
        ! clientId.empty() && ! preferences.valueExists (PreferenceKeys::analyticsClientId))
        preferences.setValue (PreferenceKeys::analyticsClientId, clientId);
}
#endif

/**
 * One `cli_command` analytics event per performed verb - strictly under the
 * same opt-in consent as the GUI (the usageStatsEnabled preference): without
 * consent, or with AUDIONAUT_DISABLE_ANALYTICS set (the test suites set it),
 * nothing is sent and no analytics state is created. The event carries only
 * the verb and its exit code.
 */
void logCliInvocation (const juce::String& verb, int exitCode, CliContext& context)
{
    if (! UsageAnalytics::hasEndpointCredentials()) // no-op builds (tests) skip everything
        return;

    if (juce::SystemStats::getEnvironmentVariable ("AUDIONAUT_DISABLE_ANALYTICS", "").isNotEmpty())
        return;

    std::unique_ptr<Preferences> owned;
    auto* preferences = context.preferences;
    if (preferences == nullptr) {
        owned = std::make_unique<Preferences>();
        owned->init ("Audionaut", "voltmer-systems"); // the app's storage domain
        preferences = owned.get();
#if JUCE_MAC
        mirrorAnalyticsConsentFromAppContainer (*preferences);
#endif
    }

    if (! UsageAnalytics::isEnabled (*preferences))
        return;

    {
        // A tight batch period plus a short flush window: the delivery
        // thread gets one real chance to post (restored events included)
        // before this short-lived process ends. Whatever is still queued is
        // saved and retried on the next consented invocation.
        UsageAnalytics analytics (*preferences, 50);
        juce::StringPairArray parameters;
        parameters.set ("verb", verb);
        parameters.set ("exit_code", juce::String (exitCode));
        analytics.logEvent ("cli_command", parameters);
        juce::Thread::sleep (600);
    }

    // The standalone binary owns no JUCE shutdown that would collect the
    // Analytics singleton; in-app the application's own teardown does.
    if (context.preferences == nullptr)
        juce::Analytics::deleteInstance();
}

} // namespace

const std::vector<CliCommandSpec>& getCliCommands()
{
    static const std::vector<CliCommandSpec> commands = {
        { "info",
          "info <project.audium> [--raw] [--json]",
          "Prints a summary of the project (tracks, clips, tempo).",
          "Prints a summary of the project. --raw dumps the full persistence JSON instead.",
          runInfo },

        { "create",
          "create <project.audium> [--channels N] [--json]",
          "Creates a new empty project with one N-channel track.",
          "Creates a new empty project (default: one stereo track) and saves it as a .audium package.",
          runCreate },

        { "import",
          "import <project.audium> <audio...> [--position SECONDS] [--json]",
          "Imports audio files into the project and saves it.",
          "Imports one or more audio files at the given position (default 0) and saves the project.",
          runImport },

        { "export",
          "export <project.audium> -o <out.wav|.flac|.aiff|.ogg|.mp3> [--sample-rate N]\n"
          "                          [--bit-depth N | --bitrate KBPS]\n"
          "                          [--channels N] [--multi-mono] [--start S] [--length S]\n"
          "                          [--no-tails] [--region NAME [--track N]] [--json]",
          "Renders the project (or one region) offline to a WAV, FLAC, AIFF, Ogg Vorbis or MP3 file.",
          "Renders the project offline (no audio device needed). The output's extension picks the format: "
          ".wav (8/16/24/32 bit), .flac (lossless, 16/24 bit, up to 8 channels), .aiff (8/16/24 bit), "
          ".ogg (Ogg Vorbis, lossy: --bitrate 64-500 kbps, up to 8 channels) or .mp3 (lossy: --bitrate "
          "96/128/160/192/256/320 kbps, mono or stereo, up to 48 kHz); lossy formats default to 192 kbps. "
          "--multi-mono writes one mono file per channel. A render to the project's end runs on for the effects' "
          "ring-out (a delay's echoes) unless --no-tails is given; a --length is kept as given. The inserts' latency "
          "is compensated, so the file lines up with the timeline. --region bounces a single region instead - always dry, "
          "without any clip's gains, fades or effects.",
          runExport },

        { "analyze",
          "analyze <project.audium|audio-file> [--types segments,beats,onsets] [--json]",
          "Runs audio analysis and caches the results.",
          "Analyses the project's audio files (or one given file) and persists the results next to the "
          "project so auto-edit/assemble and the GUI can reuse them. --types defaults to the pair "
          "auto-edit needs (segments,beats).",
          runAnalyze },

        { "auto-edit",
          "auto-edit <project.audium> [--track N] [--clip N] [--measures M]\n"
          "                          [--segments N] [--duration S] [--no-crossfades] [--json]",
          "Segments a clip using cached analysis results.",
          "Applies the auto-edit (segmentation) to a clip. Requires analysis results - run `analyze` first.",
          runAutoEdit },

        { "assemble",
          "assemble <project.audium> [--track N] [--duration S]\n"
          "                          [--mode random|sequential] [--seed N] [--no-crossfades] [--json]",
          "Assembles a new arrangement from the project's regions.",
          "Builds an arrangement of the given duration from the project's regions, sequentially or at random.",
          runAssemble },

        { "split",
          "split <project.audium> --at P [--unit bars|beats|seconds|clocks] [--json]",
          "Splits clips at a timeline position (every track).",
          "Splits the clip under the given position on every track into two, like the GUI's Split command. "
          "Bars/beats are 1-based (bar 1 = timeline start, 4/4); seconds/clocks are absolute. Default unit: bars.",
          runSplit },

        { "create-region",
          "create-region <project.audium> --name NAME --start A --end B\n"
          "                          [--unit bars|beats|seconds|clocks] [--json]",
          "Creates a named region from a timeline range.",
          "Creates a named region from the given range on every track whose clip fully contains it "
          "(the GUI's Create Region command). The name must not be taken by another region. "
          "Bars/beats are 1-based (4/4). Default unit: bars.",
          runCreateRegion },

        { "set-region",
          "set-region <project.audium> --region NAME [--rename NEW] [--track N]\n"
          "                          [--start A] [--end B | --length L] [--unit ...] [--json]",
          "Renames and/or retrims a region.",
          "Renames a region and/or edits its source-relative range (clamped to the source audio). "
          "Retrimming affects every clip that uses the region - clips have no length of their own.",
          runSetRegion },

        { "remove-clip",
          "remove-clip <project.audium> (--at P | --region NAME) [--track N]\n"
          "                          [--unit ...] [--delete-region] [--json]",
          "Removes clip(s) from the timeline.",
          "Removes the clip at a position (one clip; ambiguity across tracks needs --track) or every "
          "placement of a named region. --delete-region also drops the region unless other clips use it.",
          runRemoveClip },

        { "move-clip",
          "move-clip <project.audium> (--at P | --region NAME) [--to Q] [--to-track N|new]\n"
          "                          [--track N] [--unit ...] [--json]",
          "Moves one clip to a new timeline position and/or another track.",
          "Moves the addressed clip (the address must match exactly one) to the given position, "
          "onto the track with id N or a newly created one with --to-track new. Without --to the "
          "clip keeps its position; at least one of --to and --to-track is required.",
          runMoveClip },

        { "place-clip",
          "place-clip <project.audium> --region NAME --at P [--track N] [--unit ...] [--json]",
          "Places an existing region on the timeline.",
          "Creates a new clip from a named region at the given position, on the track that owns the region "
          "(--track only disambiguates same-named regions).",
          runPlaceClip },

        { "cleanup-regions",
          "cleanup-regions <project.audium> [--json]",
          "Deletes every region no clip uses.",
          "Deletes every region without a clip on the timeline (the GUI's Delete Unused Regions), plus "
          "resource groups left empty. The audio files stay in the package.",
          runCleanupRegions },

        { "clip-gain",
          "clip-gain <project.audium> (--at P | --region NAME) --gain G [--db]\n"
          "                          [--channel C] [--track N] [--unit ...] [--json]",
          "Sets a clip's gain (all channels, or one).",
          "Sets the addressed clip's gain - linear by default, dB with --db - on every destination "
          "channel, or one channel with --channel. The address must match exactly one clip.",
          runClipGain },

        { "clip-fades",
          "clip-fades <project.audium> (--at P | --region NAME) [--fade-in X] [--fade-out X]\n"
          "                          [--fade-in-start X] [--fade-out-end X]\n"
          "                          [--fade-in-curve C] [--fade-out-curve C]\n"
          "                          [--track N] [--unit ...] [--json]",
          "Sets a clip's fade lengths, offsets and curves.",
          "Sets the fade ramps (in the given unit; 0 clears) and curve exponents (0.1-4, 0.5 = equal "
          "power). Each value is a ramp edge measured inward from the clip edge: the fade-in runs from "
          "--fade-in-start to --fade-in after the clip start, the fade-out from --fade-out to "
          "--fade-out-end before the clip end, so a ramp lasts --fade-in minus --fade-in-start (or "
          "--fade-out minus --fade-out-end). A negative offset puts that edge outside the clip, playing "
          "source audio beyond it: --fade-out 0.25 --fade-out-end -0.25 --unit seconds is a 0.5 s ramp "
          "centred on the clip end. Values are clamped against each other within the clip.",
          runClipFades },

        { "clip-speed",
          "clip-speed <project.audium> (--at P | --region NAME) [--track N]\n"
          "                          [--ratio R | --semitones N | --length L [--unit ...]]\n"
          "                          [--mode repitch|stretch] [--lock-tempo on|off] [--tempo BPM] [--json]",
          "Sets a clip's playback speed, stretch mode or tempo lock.",
          "The ratio plays the source faster or slower (2.0 = double speed, half as long); --semitones "
          "converts (ratio = 2^(n/12)); --length fits the clip to a timeline duration in the given unit. "
          "Ratios are limited to 0.25..4.0. --mode picks varispeed (repitch, pitch and length change "
          "together) or pitch-preserving stretch. --lock-tempo on ties the clip to the project tempo "
          "(speed = project tempo / clip tempo, following tempo changes), seeding the clip tempo from "
          "the beat analysis; --tempo sets the clip tempo in BPM and locks the clip.",
          runClipSpeed },

        { "remove-track",
          "remove-track <project.audium> --track N [--json]",
          "Removes a whole track from the project.",
          "Removes the track with the given id, including its channels, clips and regions. Track ids "
          "are positions in the track list, so the ids of the tracks below shift up by one. "
          "The audio files stay in the package.",
          runRemoveTrack },

        { "remove-channel",
          "remove-channel <project.audium> --track N --channel C [--json]",
          "Removes one channel from a track.",
          "Removes channel C (0-based) from track N, like deleting a channel strip in the GUI. "
          "Channel mappings and per-channel clip gains shift down; the audio files stay in the package.",
          runRemoveChannel },

        { "track-pan",
          "track-pan <project.audium> --track N --pan P [--channel C] [--json]",
          "Pans a track's channel strips (-1 left .. 1 right).",
          "Sets the pan position of track N's channel strips, -1 (hard left) to 1 (hard right), "
          "0 centred - the pan slider of the channel view. Every strip of the track by default, one "
          "with --channel C (0-based). A mono stem has one strip; a stereo import's two strips start "
          "at -1 and 1. Playback and export both follow it.",
          runTrackPan },

        { "track-input",
          "track-input <project.audium> --track N --channel C (--from-track A (--from-channel K | --left | --right) "
          "| --device I | --default) [--json]",
          "Sets what a channel strip monitors and records: a hardware input or another track.",
          "Sets the input of channel C (0-based) of track N - the input menu of the channel strip. "
          "--from-track A feeds it from another track: one of its channels with --from-channel K (after "
          "A's inserts and its fader, before its pan), or a side of its stereo output with --left or "
          "--right. Recording the strip then prints what A plays, effects included, at the same place "
          "on the timeline. A's mute silences it, a solo does not; set A's output to internal "
          "(track-output) to keep it out of the mix meanwhile. A track cannot take a track it feeds. "
          "--device I picks hardware input I (0-based), --default the input with the strip's own number.",
          runTrackInput },

        { "track-output",
          "track-output <project.audium> --track N --channel C (--main | --internal | --device O) [--json]",
          "Sets where a channel strip goes: the main mix, a hardware output, or nowhere but the tracks that record it.",
          "Sets the output of channel C (0-based) of track N - the output menu of the channel strip. "
          "--main is the main mix, --device O the hardware output O (0-based, after the fader, without "
          "the pan), --internal neither: the strip is then heard only by the tracks that take it as "
          "their input (track-input), and its sends still run.",
          runTrackOutput },

        { "track-volume",
          "track-volume <project.audium> [--track N] [--channel C] --gain G [--db] [--relative] [--json]",
          "Sets the volume of channel strips (one track's, or all).",
          "Sets the volume of the channel strips - the fader of the mixer and the channel view. Gain G "
          "is linear (1 = unity) by default, decibels with --db. With --relative the strips change by "
          "G from where they are (linear: times G; with --db: plus G dB) instead of being set to it. "
          "Every strip of every track by default, those of track N with --track, one of them with "
          "--channel C (0-based). Playback and export both follow it.",
          runTrackVolume },

        { "create-track",
          "create-track <project.audium> [--channels N] [--name NAME] [--json]",
          "Adds a new, empty track.",
          "Adds an empty track with N channel strips (default 2) behind the existing ones, like "
          "Create Audio Track in the app; named NAME, or \"Track <number>\" without --name. The "
          "strips start centred at unity gain. The result gives the new track's id. Clips come onto "
          "it with place-clip or move-clip --to-track.",
          runCreateTrack },

        { "set-track",
          "set-track <project.audium> --track N [--name NAME] [--colour RRGGBB] [--mute on|off] "
          "[--solo on|off] [--channel C] [--json]",
          "Renames, colours, mutes or solos a track.",
          "Sets any of track N's name, its colour (RRGGBB hex, with or without #) and the mute and "
          "solo switches of its channel strips - every strip of the track by default, one with "
          "--channel C (0-based). Solo works across the whole project: while any strip is soloed, "
          "only soloed strips play. Playback and export both follow mute and solo.",
          runSetTrack },

        { "set-tempo",
          "set-tempo <project.audium> --bpm B [--json]",
          "Sets the project's tempo.",
          "Sets the tempo to B beats per minute (30 to 999). Clips are placed in bars and beats, so "
          "they keep their musical position and move in time; a clip keeps its length in seconds "
          "unless it is locked to the tempo (clip-speed --tempo), then it follows. With Ableton "
          "Link on in the app, Link sets the tempo and this is refused.",
          runSetTempo },

        { "transport",
          "transport <project.audium> [--to P] [--unit bars|beats|seconds|clocks]\n"
          "                          [--play | --stop | --record] [--json]",
          "Reads or works the transport: position, play, stop, record.",
          "Without options, reports the transport: its position, whether it plays or records. --to sets the "
          "position - where playback starts, the start marker of the timeline ruler - to P. Bars/beats are "
          "1-based (bar 1 = timeline start, 4/4); seconds/clocks are absolute. Default unit: bars. On a "
          "project open in the app the transport moves at once, without an undo step; while it plays, the "
          "playhead runs on and the next start begins at P. On a project file the position is saved with "
          "the project. --play, --stop and --record work the transport of the project open in the app, as "
          "its buttons do, and fail with not_open on a project file: --record arms the transport and "
          "starts it, or punches in while it plays, recording the channels that are record-enabled "
          "(nothing_record_enabled without one); --stop ends a take as well. With --to, the position "
          "is set first.",
          runTransport },

        { "set-main-gain",
          "set-main-gain <project.audium> --gain G [--db] [--relative] [--json]",
          "Sets the gain of the main mix.",
          "Sets the gain of the main mix - the main fader of the mixer. Gain G is linear (1 = unity) "
          "by default, decibels with --db, up to +12 dB. With --relative the gain changes by G from "
          "where it is (linear: times G; with --db: plus G dB). Playback and export both follow it.",
          runSetMainGain },

        { "add-insert",
          "add-insert <project.audium> (--track N | --aux A | --main) --type T [--at I] [--json]",
          "Adds an insert effect to a track, an aux bus or the main mix.",
          "Inserts an effect of type T (an id from list-effects, e.g. builtin:eq3) at the end of a "
          "chain, or at position I with --at. --track N is the track's chain (it processes all the "
          "track's channels together, before their faders), --aux A an aux bus's chain, --main "
          "the main mix's chain before its gain. Parameters start at their defaults - on an aux "
          "bus a dry/wet mix (the delay's) at fully wet instead, the return carrying no dry signal: "
          "set them with set-insert. Playback and export both run the inserts.",
          runAddInsert },

        { "remove-insert",
          "remove-insert <project.audium> (--track N | --aux A | --main) --index I [--json]",
          "Removes an insert effect from a chain.",
          "Removes the insert at index I (0-based, as info and add-insert list them) from the "
          "chain named like add-insert names it. The inserts after it move up.",
          runRemoveInsert },

        { "set-insert",
          "set-insert <project.audium> (--track N | --aux A | --main) --index I\n"
          "                            [--param ID --value V] [--enabled on|off] [--json]",
          "Sets an insert's parameter, or enables / disables it.",
          "Sets parameter ID (an id from list-effects, e.g. gain_db) of the insert at index I to V, "
          "clamped to the parameter's range, and/or switches the insert on or off. A disabled insert "
          "passes the signal through unchanged.",
          runSetInsert },

        { "list-effects",
          "list-effects [--type ID] [--json]",
          "Lists the effect types: the built-ins and the plugins this machine has.",
          "The effect types add-insert can create. A built-in comes with its parameters (id, name, "
          "unit, range, default); a plugin (type ids au:, vst3:, lv2:) comes with its format, "
          "manufacturer and file, and is not loaded. --type ID lists one type with its parameters, "
          "loading a plugin to read them: a plugin's parameters are normalised, 0 to 1. Needs no project.",
          runListEffects },

        { "scan-plugins",
          "scan-plugins [--format F] [--json]",
          "Scans this machine's plugins into the list the app and the verbs use.",
          "Looks through the platform's plugin folders (Audio Units on macOS, VST3 on Windows, VST3 and "
          "LV2 on Linux; one format with --format) and writes what it finds to the plugin list in the "
          "app's data folder, from where list-effects and add-insert take the types. The files are "
          "loaded in a worker process, so a plugin that crashes is blacklisted and the scan goes on; "
          "a plugin that refuses to load here (on macOS one that is not sandbox-safe) counts as a file "
          "without a plugin. Needs no project.",
          runScanPlugins },

        { "scan-plugin",
          "scan-plugin --format F [--timeout-ms N] [--allow-lowered-security] <file or identifier> [--json] | scan-plugin --serve <pipe>",
          "The scan worker: describes the plugins in plugin files (internal).",
          "Loads plugin files in this process and reports their descriptions; scan-plugins and the app "
          "run this verb in a child process so a crash takes only the worker down. With --serve it "
          "answers one file after the other over the named pipe until nobody asks any more; without, "
          "it describes one file on stdout. Not meant for the command line.",
          runScanPlugin },

        { "add-aux",
          "add-aux <project.audium> [--name N] [--json]",
          "Adds an aux bus.",
          "Adds a stereo aux bus - a send destination with its own insert chain and return into "
          "the main mix - after the existing ones, named N or \"Aux <id>\". Every project has "
          "Aux 1 and Aux 2 from the start; info lists them with their ids. Feed it with set-send, "
          "put effects on it with add-insert --aux.",
          runAddAux },

        { "remove-aux",
          "remove-aux <project.audium> --aux ID [--json]",
          "Removes an aux bus and the sends into it.",
          "Removes the aux bus with the id (as info lists it) together with every channel's send "
          "into it. The other buses keep their ids.",
          runRemoveAux },

        { "set-aux",
          "set-aux <project.audium> --aux ID [--name N] [--gain G] [--pan P]\n"
          "                         [--mute on|off] [--solo on|off] [--json]",
          "Sets an aux bus's name or return.",
          "Sets the aux bus's name and/or its return into the main mix: gain G (linear, 1 = unity), "
          "pan P (-1 left .. 1 right), mute, solo. With an aux soloed, only the soloed aux "
          "returns are heard.",
          runSetAux },

        { "set-send",
          "set-send <project.audium> --track N [--channel C] --aux ID [--level L]\n"
          "                          [--pre-fader on|off] [--mute on|off] [--json]",
          "Sets a channel strip's send into an aux bus.",
          "Sets the send from track N's channel C (every channel of the track without --channel) "
          "into the aux bus: level L (linear, 0 = off, 1 = unity), pre-fader (then the channel's "
          "gain, mute and solo do not apply to it) and mute. A send is made the first time it is "
          "set; a channel without one sends nothing. The send follows the channel's pan.",
          runSetSend },

        { "remove-send",
          "remove-send <project.audium> --track N [--channel C] --aux ID [--json]",
          "Removes a channel strip's send into an aux bus.",
          "Removes the send from track N's channel C (every channel of the track without --channel) "
          "into the aux bus with the id.",
          runRemoveSend },

        { "separate",
          "separate <project.audium> [--track N] [--clip N] [--threads N] [--model PATH]\n"
          "                          [--no-mute-source] [--backend demucs|fake] [--json]",
          "Separates a clip into Drums/Bass/Other/Vocals tracks.",
          "Renders the clip, runs the Demucs (htdemucs) stem separator on it and adds one new track "
          "per stem, aligned with the source clip, and mutes the source track (keep it audible with --no-mute-source). Needs the model weights, which the app downloads "
          "into its Models folder (Settings > Separation); --model points at a copy elsewhere. "
          "Takes minutes for a full song; --threads defaults to the physical core count. "
          "--backend fake skips the model and copies the clip into the Vocals stem (for testing).",
          runSeparate },
    };

    return commands;
}

int performCliCommand (const juce::ArgumentList& args, CliContext& context)
{
    if (args.size() == 0)
        return cliCommandNotPerformed;

    auto& first = args.arguments.getReference (0);
    if (first.isOption())
        return cliCommandNotPerformed;

    for (auto& spec : getCliCommands()) {
        if (first.text == spec.verb) {
            // When the app holds this project, the verb belongs to it: it can
            // answer from the live document instead of the last save, and
            // nothing of ours reaches the user's project file.
            //
            // Not while we ARE the host: the marker is still published, so a
            // hosted verb would find it and connect back to itself.
            if (! isHostedExecution()) {
                if (auto routed = agent::routeCommand (args, spec.verb,
                                                       agent::isHostableVerb (spec.verb), context);
                    routed.handled) {
                    logCliInvocation (spec.verb, routed.exitCode, context);
                    return routed.exitCode;
                }
            }

            auto exitCode = exitFailure;
            try {
                exitCode = spec.run (args, context);
            }
            catch (const std::exception& e) {
                exitCode = context.fail (exitFailure, "exception", e.what());
            }
            catch (...) {
                exitCode = context.fail (exitFailure, "exception", "unknown error");
            }
            logCliInvocation (spec.verb, exitCode, context);
            return exitCode;
        }
    }

    return cliCommandNotPerformed;
}

int failUnknownCommand (const juce::ArgumentList& args, CliContext& context)
{
    juce::StringArray verbs;
    for (auto& spec : getCliCommands())
        verbs.add (spec.verb);

    const auto known = "; known commands: " + verbs.joinIntoString (", ").toStdString();

    if (args.size() == 0)
        return context.fail (exitUsage, "unknown_command", "no command given" + known);

    return context.fail (exitUsage, "unknown_command",
                         "unknown command \"" + args.arguments.getReference (0).text.toStdString() + "\"" + known);
}

} // namespace cli
} // namespace audium
