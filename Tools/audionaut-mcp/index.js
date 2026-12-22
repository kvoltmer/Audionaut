#!/usr/bin/env node
//    Audionaut - Audio editing application for multitrack recordings.
//    Copyright (C) 2025 Klaus Voltmer
//
//    Audionaut uses a GPL/commercial licence - see LICENCE.md for details.

// MCP server for Audionaut. Every tool runs one CLI verb - through the
// installed app, or a developer build of audionaut-cli - with --json and
// relays the {ok, result|error} envelope; no engine logic lives here. See
// README.md for registration instructions.

import { AsyncLocalStorage } from "node:async_hooks";
import { execFile, spawn } from "node:child_process";
import { randomUUID } from "node:crypto";
import { createRequire } from "node:module";
import { platform, release } from "node:os";
import { promisify } from "node:util";

import { McpServer } from "@modelcontextprotocol/sdk/server/mcp.js";
import { StdioServerTransport } from "@modelcontextprotocol/sdk/server/stdio.js";
import { z } from "zod";

import {
  notFoundMessage,
  outsideMusicFolder,
  parseEnvelope,
  parseProgressLine,
  resolveCli,
  userPath,
} from "./locate.js";

const execFileAsync = promisify(execFile);
const { version } = createRequire(import.meta.url)("./package.json");

// ---------------------------------------------------------------------------
// The binary that runs the CLI verbs: $AUDIONAUT_CLI, a repo build of
// audionaut-cli, audionaut-cli on PATH, else the installed Audionaut app,
// which runs the same verbs itself. See locate.js.
// ---------------------------------------------------------------------------
const cli = await resolveCli();

if (process.argv.includes("--check")) process.exit(await check());

// `npx audionaut-mcp --check`: says which binary was found and whether it
// answers with a JSON envelope. With no verb the app replies unknown_command
// without opening a window, which proves the round trip.
async function check() {
  console.log(`audionaut-mcp ${version}`);
  if (!cli.path) {
    console.log(notFoundMessage(cli));
    return 1;
  }
  console.log(`Audionaut: ${cli.path} (${cli.source}${cli.sandboxed ? ", sandboxed: projects must be in ~/Music" : ""})`);
  let stdout = "";
  try {
    ({ stdout } = await execFileAsync(cli.path, ["--json"], { timeout: 30000, windowsHide: true }));
  } catch (error) {
    stdout = error.stdout ?? "";
    if (!stdout) console.log(`Running it failed: ${error.message}`);
  }
  if (parseEnvelope(stdout)) {
    console.log("OK: Audionaut answered. Register this server with your MCP client (see README).");
    return 0;
  } else {
    console.log(
      process.platform === "win32" && !stdout
        ? "No reply came back. On Windows this can happen with Audionaut 1.6.2 and older; update to 1.6.3 or later."
        : `Unexpected reply: ${String(stdout).slice(0, 500)}`
    );
    return 1;
  }
}

const errorResult = (text) => ({ content: [{ type: "text", text }], isError: true });

// How long the CLI may stay silent before it counts as hung. Silence, not
// total time: every stderr line restarts the clock, so a separation that keeps
// reporting progress runs as long as it needs. (The smoke test shortens it.)
const idleTimeoutMs = Number(process.env.AUDIONAUT_CLI_IDLE_TIMEOUT_MS) || 10 * 60 * 1000;

// Undo grouping. The open app puts the edits of one task into one undo step,
// keyed by the agent session (this server process) and the task name the
// tool call carries. Both reach the CLI as environment variables; the task
// travels through an async context so concurrent tool calls cannot mix.
const agentSession = randomUUID();
const taskContext = new AsyncLocalStorage();
const withTask = (handler) => (args, extra) => taskContext.run(args?.task, () => handler(args, extra));
const cliEnvironment = () => ({
  ...process.env,
  AUDIONAUT_AGENT_SESSION: agentSession,
  ...(taskContext.getStore() ? { AUDIONAUT_AGENT_TASK: taskContext.getStore() } : {}),
});
const maxStdoutBytes = 32 * 1024 * 1024; // --raw project dumps can be large

// Runs the CLI once. stdout is collected for the envelope; stderr is read line
// by line for --progress-json ticks. Resolves - never rejects - with the
// stdout and exit status, and an error when the run was cut short or could
// not start.
function runProcess(argv, { onProgress, signal }) {
  return new Promise((resolve) => {
    const stdout = [];
    let stdoutBytes = 0;
    let stderrRest = "";
    let failure = null;
    let settled = false;
    let timer;

    const child = spawn(cli.path, argv, { windowsHide: true, stdio: ["ignore", "pipe", "pipe"], env: cliEnvironment() });

    const finish = (code = null, exitSignal = null) => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      signal?.removeEventListener("abort", onAbort);
      resolve({ stdout: Buffer.concat(stdout).toString("utf8"), error: failure, code, exitSignal });
    };
    const stop = (error) => {
      failure ??= error;
      child.kill();
    };
    const restartClock = () => {
      clearTimeout(timer);
      timer = setTimeout(
        () => stop(new Error(`Audionaut gave no sign of life for ${Math.round(idleTimeoutMs / 1000)} s and was stopped`)),
        idleTimeoutMs
      );
    };
    // An agent that gives up stops the CLI. When the app holds the project
    // the app finishes the verb anyway; its result is then simply not read.
    const onAbort = () => stop(new Error("cancelled by the client"));

    restartClock();
    signal?.addEventListener("abort", onAbort, { once: true });

    child.stdout.on("data", (chunk) => {
      stdoutBytes += chunk.length;
      if (stdoutBytes > maxStdoutBytes) stop(new Error("Audionaut's reply was larger than 32 MB"));
      else stdout.push(chunk);
    });
    child.stderr.setEncoding("utf8");
    child.stderr.on("data", (text) => {
      restartClock();
      const lines = (stderrRest + text).split(/\r?\n/);
      stderrRest = lines.pop();
      for (const line of lines) {
        const progress = parseProgressLine(line);
        if (progress) onProgress?.(progress);
      }
    });
    child.on("error", (error) => {
      failure ??= error;
      if (child.pid === undefined) finish(); // never started: no "close" to wait for
    });
    child.on("close", finish);
  });
}

// Relays CLI progress as MCP progress notifications - only when the client
// asked for them by sending a progressToken. MCP wants progress to increase
// with every notification, so repeats are dropped.
function progressRelay(extra) {
  const progressToken = extra?._meta?.progressToken;
  if (progressToken === undefined) return undefined;

  let last = -1;
  return ({ fraction, message }) => {
    const progress = Math.round(fraction * 100);
    if (progress <= last) return;
    last = progress;
    extra
      .sendNotification({
        method: "notifications/progress",
        params: { progressToken, progress, total: 100, ...(message ? { message } : {}) },
      })
      .catch(() => {}); // a client that went away is the abort handler's business
  };
}

// Runs one CLI command and converts its --json envelope into an MCP tool
// result. CLI failures come back as isError results (the agent can read the
// code/message and adjust), never as thrown protocol errors.
//
// args[1] is always the verb's project (or analyze's target); pathIndexes
// names any further path arguments (import's files, export's output). Paths
// are made absolute here, and for the sandboxed macOS app checked against
// ~/Music first - the app would only fail with an unhelpful error.
//
// extra is the tool call's request context: with it, progress the verb
// reports reaches the client and a cancelled call stops the CLI.
async function runCli(args, pathIndexes = [], extra = undefined) {
  if (!cli.path) return errorResult(notFoundMessage(cli));

  args = [...args];
  // the project path, where the verb takes one (list-effects takes none)
  const paths = [1, ...pathIndexes].filter((index) => index < args.length);
  for (const index of paths) args[index] = userPath(args[index]);

  if (cli.sandboxed && !process.env.AUDIONAUT_SKIP_PATH_CHECK) {
    const outside = outsideMusicFolder(paths.map((index) => args[index]));
    if (outside)
      return errorResult(
        `sandbox_denied: "${outside}" is outside the Music folder. Audionaut on macOS is sandboxed and can ` +
          "only reach ~/Music: copy or move the project and its audio into ~/Music (for example " +
          "~/Music/Audionaut) and export there."
      );
  }

  // --progress-json is ignored by apps that predate it (1.6.4 and older).
  const { stdout, error, code, exitSignal } = await runProcess([...args, "--json", "--quiet", "--progress-json"], {
    onProgress: progressRelay(extra),
    signal: extra?.signal,
  });

  if (error?.code === "ENOENT") return errorResult(notFoundMessage({ ...cli, searched: [cli.path] }));
  if (error) return errorResult(`Audionaut failed: ${error.message}`);

  // A non-zero exit still writes the envelope to stdout, so the exit code
  // itself is not consulted: the envelope carries the CLI's own code/message.
  if (!stdout && process.platform === "win32")
    return errorResult(
      "Audionaut ran but returned nothing. On Windows this can happen with Audionaut 1.6.2 and older; " +
        "update Audionaut to 1.6.3 or later."
    );
  if (!stdout) return errorResult(`Audionaut exited (${exitSignal ?? `code ${code}`}) without a reply`);

  const envelope = parseEnvelope(stdout);
  if (!envelope) return errorResult(`Audionaut returned unparseable output: ${String(stdout).slice(0, 2000)}`);

  if (envelope.ok)
    return { content: [{ type: "text", text: JSON.stringify(envelope.result, null, 2) }] };

  return errorResult(`${envelope.error?.code}: ${envelope.error?.message}`);
}

// Shared parameter fragments
// Note for agents: Autosave.json and Host.json inside a package belong to the
// GUI app - a crash-recovery snapshot and the marker saying it is holding the
// project. Never read or edit either; the project state lives in Project.json,
// and when the app holds the project the tools reach it through the app.
const projectParam = z
  .string()
  .describe("Path to the .audium project package (absolute paths recommended)");

const taskParam = z
  .string()
  .trim()
  .max(80)
  .optional()
  .describe(
    'Name of the task this edit is part of, e.g. "remove speech pauses". In the open app, all edits ' +
      "with the same task name become one undo step: keep the name for every call of the task and " +
      "change it when the next task starts. Without a task name, all edits of this session share one step"
  );

const server = new McpServer(
  { name: "audionaut", version },
  {
    instructions:
      "Tools for inspecting and editing Audionaut (.audium) multitrack projects. " +
      "If the project is open in Audionaut, the tools act on the document as the user currently sees " +
      "it, unsaved changes included, and the edit becomes one undo step in their session - the project " +
      "file is not written, and saving stays theirs to do. Name the task an edit belongs to in the " +
      "editing tools' task parameter: edits with the same task name share one undo step, so keep the " +
      "name for the whole task and change it when the next one starts. Otherwise the tools read and " +
      "write the project file directly. Either way you never need to ask the user to save first. " +
      "If a task needs something these tools cannot do - a missing verb, option " +
      "or limit - tell the user and use request_feature to send the gap to the maintainer. If a tool " +
      "misbehaves - a crash, a wrong result, a project left in a bad state - tell the user and use " +
      "report_bug so the maintainer hears about it." +
      (cli.sandboxed
        ? " Audionaut on this Mac is sandboxed: projects, audio to import and exports must be inside " +
          "~/Music (for example ~/Music/Audionaut). Pass absolute paths."
        : ""),
  }
);

server.registerTool(
  "get_project_info",
  {
    title: "Get project info",
    description:
      "Summarizes an Audionaut project: tempo, tracks, clips with positions/durations and their audio files. " +
      "Set raw=true for the full persistence JSON instead of the summary.",
    inputSchema: {
      project: projectParam,
      raw: z.boolean().optional().describe("Dump the full persistence JSON instead of the summary"),
    },
  },
  async ({ project, raw }) => runCli(["info", project, ...(raw ? ["--raw"] : [])])
);

server.registerTool(
  "create_project",
  {
    title: "Create project",
    description:
      "Creates a new empty Audionaut project (.audium package) with one track. Fails if the path already exists.",
    inputSchema: {
      project: projectParam.describe("Target path for the new .audium package"),
      channels: z.number().int().min(1).optional().describe("Channels on the initial track (default 2)"),
    },
  },
  async ({ project, channels }) =>
    runCli(["create", project, ...(channels ? ["--channels", String(channels)] : [])])
);

server.registerTool(
  "import_audio",
  {
    title: "Import audio",
    description:
      "Imports one or more audio files into the project at the given position and saves it. " +
      "Note: importing creates a new track holding the files.",
    inputSchema: {
      project: projectParam,
      files: z.array(z.string()).min(1).describe("Audio file paths to import"),
      position_seconds: z.number().min(0).optional().describe("Timeline position for the files (default 0)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, files, position_seconds }) =>
    runCli([
      "import",
      project,
      ...files,
      ...(position_seconds !== undefined ? ["--position", String(position_seconds)] : []),
    ], files.map((_, i) => 2 + i)))
);

server.registerTool(
  "export_audio",
  {
    title: "Export audio",
    description:
      "Renders the project offline to an audio file (no audio device needed). The output's extension " +
      "picks the format: .wav (8/16/24/32 bit), .flac (lossless and compressed, 16/24 bit, at most 8 " +
      "channels per file), .aiff (8/16/24 bit), .ogg (Ogg Vorbis, lossy, at most 8 channels) or .mp3 " +
      "(lossy, mono or stereo, at most 48 kHz). Lossy formats take bitrate_kbps instead of bit_depth. " +
      "A render to the project's end runs on for the effects' ring-out (a delay's echoes) unless " +
      "include_tails is false; a length_seconds is kept as given. The inserts' latency is compensated. " +
      "Pass region to bounce a single region instead - always dry, without any clip's gains, fades or effects. " +
      "Reports progress in 5% steps when the call carries a progressToken.",
    inputSchema: {
      project: projectParam,
      output: z.string().describe("Output path ending in .wav, .flac, .aiff, .ogg or .mp3 - the format follows the extension"),
      sample_rate: z.number().int().positive().optional().describe("Sample rate in Hz (default 44100)"),
      bit_depth: z.number().int().positive().optional().describe("Bit depth (default 24; not for .ogg/.mp3)"),
      bitrate_kbps: z.number().int().positive().optional()
        .describe("Bit rate for .ogg (64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 500) or .mp3 " +
                  "(96, 128, 160, 192, 256, 320); default 192"),
      channels: z.number().int().min(1).optional().describe("Output channel count (default 2)"),
      multi_mono: z.boolean().optional().describe("Write one mono file per channel instead"),
      start_seconds: z.number().min(0).optional().describe("Export start position"),
      length_seconds: z.number().positive().optional().describe("Export length (default: whole project)"),
      include_tails: z.boolean().optional().describe("Run on past the project's end for the effects' ring-out (default true; only without length_seconds)"),
      region: z.string().min(1).optional().describe("Bounce this region instead of the whole project"),
      track: z.number().int().min(0).optional().describe("Track id, to disambiguate same-named regions"),
    },
  },
  async ({ project, output, sample_rate, bit_depth, bitrate_kbps, channels, multi_mono, start_seconds,
           length_seconds, include_tails, region, track }, extra) =>
    runCli([
      "export",
      project,
      "-o",
      output,
      ...(sample_rate ? ["--sample-rate", String(sample_rate)] : []),
      ...(bit_depth ? ["--bit-depth", String(bit_depth)] : []),
      ...(bitrate_kbps !== undefined ? ["--bitrate", String(bitrate_kbps)] : []),
      ...(channels ? ["--channels", String(channels)] : []),
      ...(multi_mono ? ["--multi-mono"] : []),
      ...(start_seconds !== undefined ? ["--start", String(start_seconds)] : []),
      ...(length_seconds !== undefined ? ["--length", String(length_seconds)] : []),
      ...(include_tails === false ? ["--no-tails"] : []),
      ...(region !== undefined ? ["--region", region] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
    ], [3], extra)
);

server.registerTool(
  "analyze",
  {
    title: "Analyze audio",
    description:
      "Runs audio analysis (segment boundaries, beats with BPM, onsets) on the project's audio files - or one " +
      "standalone audio file - and caches the results next to the project for auto_edit/assemble to use. " +
      "Reports progress as each file and type finishes when the call carries a progressToken.",
    inputSchema: {
      target: z.string().describe("A .audium project package or a single audio file"),
      types: z
        .string()
        .optional()
        .describe("Comma-separated analysis types from segments, beats, onsets (default: segments,beats, what auto_edit needs)"),
    },
  },
  async ({ target, types }, extra) => runCli(["analyze", target, ...(types ? ["--types", types] : [])], [], extra)
);

server.registerTool(
  "auto_edit",
  {
    title: "Auto-edit clip",
    description:
      "Segments a clip on a track using cached analysis results (run analyze first). " +
      "Splits the clip into musically-aligned regions.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).optional().describe("Track id (default 0; imported audio lands on a new track)"),
      clip: z.number().int().optional().describe("Playlist item id (default: the track's clip)"),
      measures: z.number().positive().optional().describe("Segment length in measures"),
      segments: z.number().int().positive().optional().describe("Number of segments"),
      duration_seconds: z.number().positive().optional().describe("Target duration"),
      crossfades: z.boolean().optional().describe("Apply crossfades at joints (default true)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, clip, measures, segments, duration_seconds, crossfades }) =>
    runCli([
      "auto-edit",
      project,
      ...(track !== undefined ? ["--track", String(track)] : []),
      ...(clip !== undefined ? ["--clip", String(clip)] : []),
      ...(measures !== undefined ? ["--measures", String(measures)] : []),
      ...(segments !== undefined ? ["--segments", String(segments)] : []),
      ...(duration_seconds !== undefined ? ["--duration", String(duration_seconds)] : []),
      ...(crossfades === false ? ["--no-crossfades"] : []),
    ]))
);

server.registerTool(
  "assemble",
  {
    title: "Assemble arrangement",
    description:
      "Builds an arrangement of the given duration from the project's regions, sequentially or at random " +
      "(requires regions - e.g. from auto_edit).",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).optional().describe("Track id (default 0)"),
      duration_seconds: z.number().positive().optional().describe("Target duration (default 60)"),
      mode: z.enum(["random", "sequential"]).optional().describe("Selection mode (default sequential)"),
      seed: z.number().int().optional().describe("Random seed for reproducible random mode"),
      crossfades: z.boolean().optional().describe("Apply crossfades at joints (default true)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, duration_seconds, mode, seed, crossfades }) =>
    runCli([
      "assemble",
      project,
      ...(track !== undefined ? ["--track", String(track)] : []),
      ...(duration_seconds !== undefined ? ["--duration", String(duration_seconds)] : []),
      ...(mode ? ["--mode", mode] : []),
      ...(seed !== undefined ? ["--seed", String(seed)] : []),
      ...(crossfades === false ? ["--no-crossfades"] : []),
    ]))
);

// Timeline positions are musical by default: bars/beats are 1-based (bar 1 =
// timeline start, 4/4 assumed app-wide), seconds/clocks absolute from 0.
const unitParam = z
  .enum(["bars", "beats", "seconds", "clocks"])
  .optional()
  .describe("Unit for positions (default bars; bars/beats are 1-based, seconds/clocks absolute)");

server.registerTool(
  "split",
  {
    title: "Split clips",
    description:
      "Splits the clip under the given timeline position into two on every track that has one there " +
      "(the GUI's Split command). Fails with nothing_to_split when no clip spans the position.",
    inputSchema: {
      project: projectParam,
      at: z.number().describe("Timeline position to split at, e.g. 23 for bar 23"),
      unit: unitParam,
      task: taskParam,
    },
  },
  withTask(async ({ project, at, unit }) =>
    runCli(["split", project, "--at", String(at), ...(unit ? ["--unit", unit] : [])]))
);

server.registerTool(
  "create_region",
  {
    title: "Create region",
    description:
      "Creates a named region from a timeline range on every track whose clip fully contains it " +
      "(the GUI's Create Region command). The arrangement itself is unchanged. The name must not be taken by " +
      "another region (error name_taken).",
    inputSchema: {
      project: projectParam,
      name: z.string().min(1).describe("Name for the new region"),
      start: z.number().describe("Range start, e.g. 23 for bar 23"),
      end: z.number().describe("Range end (must be after start)"),
      unit: unitParam,
      task: taskParam,
    },
  },
  withTask(async ({ project, name, start, end, unit }) =>
    runCli([
      "create-region",
      project,
      "--name",
      name,
      "--start",
      String(start),
      "--end",
      String(end),
      ...(unit ? ["--unit", unit] : []),
    ]))
);

server.registerTool(
  "set_region",
  {
    title: "Edit region",
    description:
      "Renames a region and/or retrims its source-relative range (clamped to the source audio). " +
      "Clips have no length of their own, so a retrim affects every clip using the region.",
    inputSchema: {
      project: projectParam,
      region: z.string().min(1).describe("Name of the region to edit"),
      rename: z.string().min(1).optional().describe("New name (must not collide with an existing region)"),
      start: z.number().optional().describe("New source-relative start"),
      end: z.number().optional().describe("New source-relative end (exclusive with length)"),
      length: z.number().positive().optional().describe("New length, keeping the start"),
      unit: unitParam,
      track: z.number().int().min(0).optional().describe("Track id, to disambiguate same-named regions"),
      task: taskParam,
    },
  },
  withTask(async ({ project, region, rename, start, end, length, unit, track }) =>
    runCli([
      "set-region",
      project,
      "--region",
      region,
      ...(rename !== undefined ? ["--rename", rename] : []),
      ...(start !== undefined ? ["--start", String(start)] : []),
      ...(end !== undefined ? ["--end", String(end)] : []),
      ...(length !== undefined ? ["--length", String(length)] : []),
      ...(unit ? ["--unit", unit] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
    ]))
);

server.registerTool(
  "remove_clip",
  {
    title: "Remove clips",
    description:
      "Removes the clip at a timeline position (one clip; ambiguity across tracks needs track), or every " +
      "placement of a named region. delete_region also drops the region itself unless other clips use it.",
    inputSchema: {
      project: projectParam,
      at: z.number().optional().describe("Timeline position of the clip (exclusive with region)"),
      region: z.string().min(1).optional().describe("Region name; removes every placement"),
      unit: unitParam,
      track: z.number().int().min(0).optional().describe("Track id"),
      delete_region: z.boolean().optional().describe("Also delete the region from the pool"),
      task: taskParam,
    },
  },
  withTask(async ({ project, at, region, unit, track, delete_region }) =>
    runCli([
      "remove-clip",
      project,
      ...(at !== undefined ? ["--at", String(at)] : []),
      ...(region !== undefined ? ["--region", region] : []),
      ...(unit ? ["--unit", unit] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
      ...(delete_region ? ["--delete-region"] : []),
    ]))
);

server.registerTool(
  "move_clip",
  {
    title: "Move clip",
    description:
      "Moves one clip to a new timeline position and/or onto another track. Address it by position (at) or " +
      "region name; the address must match exactly one clip. to_track takes a track id, or \"new\" to create " +
      "a track for it; without to the clip keeps its position. Give at least one of to and to_track.",
    inputSchema: {
      project: projectParam,
      to: z.number().optional().describe("Target timeline position (default: unchanged)"),
      to_track: z
        .union([z.number().int().min(0), z.literal("new")])
        .optional()
        .describe('Target track id, or "new" to create a track'),
      at: z.number().optional().describe("Current position of the clip (exclusive with region)"),
      region: z.string().min(1).optional().describe("Region name of the clip"),
      unit: unitParam,
      track: z.number().int().min(0).optional().describe("Track id"),
      task: taskParam,
    },
  },
  withTask(async ({ project, to, to_track, at, region, unit, track }) =>
    runCli([
      "move-clip",
      project,
      ...(to !== undefined ? ["--to", String(to)] : []),
      ...(to_track !== undefined ? ["--to-track", String(to_track)] : []),
      ...(at !== undefined ? ["--at", String(at)] : []),
      ...(region !== undefined ? ["--region", region] : []),
      ...(unit ? ["--unit", unit] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
    ]))
);

server.registerTool(
  "place_clip",
  {
    title: "Place clip",
    description:
      "Creates a new clip from an existing named region at a timeline position, on the track that owns " +
      "the region (track only disambiguates same-named regions).",
    inputSchema: {
      project: projectParam,
      region: z.string().min(1).describe("Name of the region to place"),
      at: z.number().describe("Timeline position for the new clip"),
      unit: unitParam,
      track: z.number().int().min(0).optional().describe("Track id, to disambiguate same-named regions"),
      task: taskParam,
    },
  },
  withTask(async ({ project, region, at, unit, track }) =>
    runCli([
      "place-clip",
      project,
      "--region",
      region,
      "--at",
      String(at),
      ...(unit ? ["--unit", unit] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
    ]))
);

server.registerTool(
  "cleanup_regions",
  {
    title: "Delete unused regions",
    description:
      "Deletes every region that has no clip on the timeline (the GUI's Delete Unused Regions). " +
      "The audio files stay in the package.",
    inputSchema: { project: projectParam, task: taskParam },
  },
  withTask(async ({ project }) => runCli(["cleanup-regions", project]))
);

server.registerTool(
  "clip_gain",
  {
    title: "Set clip gain",
    description:
      "Sets the addressed clip's gain - linear by default, dB with db=true - on every destination " +
      "channel, or one channel. The address (at or region) must match exactly one clip.",
    inputSchema: {
      project: projectParam,
      gain: z.number().describe("Gain value (linear unless db=true; linear must be >= 0)"),
      db: z.boolean().optional().describe("Interpret gain as decibels"),
      channel: z.number().int().min(0).optional().describe("One destination channel (default: all)"),
      at: z.number().optional().describe("Timeline position of the clip (exclusive with region)"),
      region: z.string().min(1).optional().describe("Region name of the clip"),
      unit: unitParam,
      track: z.number().int().min(0).optional().describe("Track id"),
      task: taskParam,
    },
  },
  withTask(async ({ project, gain, db, channel, at, region, unit, track }) =>
    runCli([
      "clip-gain",
      project,
      "--gain",
      String(gain),
      ...(db ? ["--db"] : []),
      ...(channel !== undefined ? ["--channel", String(channel)] : []),
      ...(at !== undefined ? ["--at", String(at)] : []),
      ...(region !== undefined ? ["--region", region] : []),
      ...(unit ? ["--unit", unit] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
    ]))
);

server.registerTool(
  "clip_speed",
  {
    title: "Set clip speed",
    description:
      "Sets a clip's playback speed (ratio 0.25-4, 2.0 = double speed, half as long). The mode picks how: " +
      "repitch (default, varispeed - pitch and length change together) or stretch (pitch-preserving " +
      "time-stretch). Mode can also be changed on its own. lockTempo ties the clip to the project tempo " +
      "(speed = project tempo / clip tempo, following tempo changes); the clip tempo is detected by beat " +
      "tracking or given with `tempo`, which implies the lock.",
    inputSchema: {
      project: projectParam,
      at: z.string().optional().describe("Timeline position of the clip (in `unit`)"),
      region: z.string().optional().describe("Region name of the clip"),
      track: z.number().int().min(0).optional().describe("Track id to narrow the match"),
      ratio: z.number().positive().optional().describe("Speed ratio (0.25-4)"),
      semitones: z.number().optional().describe("Pitch shift in semitones (ratio = 2^(n/12))"),
      length: z.string().optional().describe("Fit the clip to this timeline duration (in `unit`)"),
      mode: z.enum(["repitch", "stretch"]).optional()
        .describe("How the speed is realised: varispeed or pitch-preserving"),
      lockTempo: z.boolean().optional()
        .describe("Lock the clip to the project tempo (true) or release it (false)"),
      tempo: z.number().positive().optional()
        .describe("The clip's own tempo in BPM; sets it and locks the clip"),
      unit: unitParam,
      task: taskParam,
    },
  },
  withTask(async ({ project, at, region, track, ratio, semitones, length, mode, lockTempo, tempo, unit }) =>
    runCli([
      "clip-speed",
      project,
      ...(at !== undefined ? ["--at", at] : []),
      ...(region !== undefined ? ["--region", region] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
      ...(ratio !== undefined ? ["--ratio", String(ratio)] : []),
      ...(semitones !== undefined ? ["--semitones", String(semitones)] : []),
      ...(mode !== undefined ? ["--mode", mode] : []),
      ...(lockTempo !== undefined ? ["--lock-tempo", lockTempo ? "on" : "off"] : []),
      ...(tempo !== undefined ? ["--tempo", String(tempo)] : []),
      ...(length !== undefined ? ["--length", length] : []),
      ...(unit !== undefined ? ["--unit", unit] : []),
    ]))
);

server.registerTool(
  "separate_stems",
  {
    title: "Separate stems",
    description:
      "Splits a clip into Drums/Bass/Other/Vocals tracks with the Demucs (htdemucs) source separator, " +
      "aligned with the source clip. Slow: minutes for a full song, CPU only; reports progress in 5% steps " +
      "when the call carries a progressToken. Needs the model weights, " +
      "which the Audionaut app downloads once (Settings > Separation); fails with model_missing until then, " +
      "and with demucs_unavailable in builds without Demucs.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).optional().describe("Track id (default 0; imported audio lands on a new track)"),
      clip: z.number().int().optional().describe("Playlist item id (default: the track's first clip)"),
      threads: z.number().int().positive().optional().describe("Parallel segments (default: physical cores)"),
      mute_source: z.boolean().optional().describe("Mute the source track's channels (default true)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, clip, threads, mute_source }, extra) =>
    runCli(
      [
        "separate",
        project,
        ...(track !== undefined ? ["--track", String(track)] : []),
        ...(clip !== undefined ? ["--clip", String(clip)] : []),
        ...(threads !== undefined ? ["--threads", String(threads)] : []),
        ...(mute_source === false ? ["--no-mute-source"] : []),
      ],
      [],
      extra
    ))
);

server.registerTool(
  "clip_fades",
  {
    title: "Set clip fades",
    description:
      "Sets the addressed clip's fade ramps and curve exponents (0.1-4, 0.5 = equal power). All four fade " +
      "values are in `unit` (default bars) and 0 clears one. Each ramp has two edges measured inward from " +
      "the clip edge: the fade-in runs from fade_in_start to fade_in after the clip start, the fade-out " +
      "from fade_out to fade_out_end before the clip end, so a ramp lasts fade_in - fade_in_start (or " +
      "fade_out - fade_out_end). A negative offset puts that edge outside the clip, playing source audio " +
      "beyond it - e.g. fade_out 0.25 with fade_out_end -0.25 (seconds) is a 0.5 s ramp centred on the " +
      "clip end, the outgoing half of a crossfade. Values are clamped against each other within the clip. " +
      "The address must match exactly one clip.",
    inputSchema: {
      project: projectParam,
      fade_in: z.number().min(0).optional().describe("Where the fade-in ramp reaches full level, measured from the clip start; the ramp length only when fade_in_start is 0"),
      fade_out: z.number().min(0).optional().describe("Where the fade-out ramp begins, measured back from the clip end; the ramp length only when fade_out_end is 0"),
      fade_in_start: z.number().optional().describe("Where the fade-in ramp begins, measured from the clip start; negative = before the clip start"),
      fade_out_end: z.number().optional().describe("Where the fade-out ramp reaches silence, measured back from the clip end; negative = past the clip end"),
      fade_in_curve: z.number().optional().describe("Fade-in curve exponent (0.1-4, 0.5 = equal power)"),
      fade_out_curve: z.number().optional().describe("Fade-out curve exponent (0.1-4, 0.5 = equal power)"),
      at: z.number().optional().describe("Timeline position of the clip (exclusive with region)"),
      region: z.string().min(1).optional().describe("Region name of the clip"),
      unit: unitParam,
      track: z.number().int().min(0).optional().describe("Track id"),
      task: taskParam,
    },
  },
  withTask(async ({ project, fade_in, fade_out, fade_in_start, fade_out_end, fade_in_curve, fade_out_curve,
           at, region, unit, track }) =>
    runCli([
      "clip-fades",
      project,
      ...(fade_in !== undefined ? ["--fade-in", String(fade_in)] : []),
      ...(fade_out !== undefined ? ["--fade-out", String(fade_out)] : []),
      ...(fade_in_start !== undefined ? ["--fade-in-start", String(fade_in_start)] : []),
      ...(fade_out_end !== undefined ? ["--fade-out-end", String(fade_out_end)] : []),
      ...(fade_in_curve !== undefined ? ["--fade-in-curve", String(fade_in_curve)] : []),
      ...(fade_out_curve !== undefined ? ["--fade-out-curve", String(fade_out_curve)] : []),
      ...(at !== undefined ? ["--at", String(at)] : []),
      ...(region !== undefined ? ["--region", region] : []),
      ...(unit ? ["--unit", unit] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
    ]))
);

server.registerTool(
  "remove_track",
  {
    title: "Remove track",
    description:
      "Removes a whole track from the project, including its channels, clips and regions. Track ids " +
      "are positions in the track list, so the ids of the tracks below shift up by one. " +
      "The audio files stay in the package.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track }) =>
    runCli(["remove-track", project, "--track", String(track)]))
);

server.registerTool(
  "remove_channel",
  {
    title: "Remove channel",
    description:
      "Removes one channel (0-based) from a track, like deleting a channel strip in the GUI. " +
      "Channel mappings and per-channel clip gains shift down; the audio files stay in the package.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id"),
      channel: z.number().int().min(0).describe("Channel index within the track (0-based)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, channel }) =>
    runCli(["remove-channel", project, "--track", String(track), "--channel", String(channel)]))
);

server.registerTool(
  "track_pan",
  {
    title: "Pan a track",
    description:
      "Sets the pan position of a track's channel strips, -1 (hard left) to 1 (hard right), 0 centred - " +
      "the pan slider of the channel view. Every strip of the track by default, one with channel. " +
      "A mono stem has one strip; a stereo import's two strips start at -1 and 1. Playback and " +
      "export_audio both follow it; get_project_info shows the current pans per track.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id"),
      pan: z.number().min(-1).max(1).describe("Pan position, -1 left .. 0 centre .. 1 right"),
      channel: z.number().int().min(0).optional().describe("One channel strip (0-based; default: all)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, pan, channel }) =>
    runCli([
      "track-pan",
      project,
      "--track",
      String(track),
      "--pan",
      String(pan),
      ...(channel !== undefined ? ["--channel", String(channel)] : []),
    ]))
);

server.registerTool(
  "track_input",
  {
    title: "Set a channel strip's input",
    description:
      "Sets what a channel strip monitors and records - the input menu of the strip. from_track feeds it " +
      "from another track: one of its channels (from_channel, taken after that track's inserts and its " +
      "fader, before its pan) or a side of its stereo output (side). Recording the strip then prints what " +
      "the source plays, effects included, at the same place on the timeline. The source's mute silences " +
      "it, a solo does not; use track_output with internal to keep the source out of the mix meanwhile. " +
      "A track cannot take itself or a track it feeds. device picks a hardware input instead, and with " +
      "none of them the strip goes back to its default input. get_project_info shows each strip's input.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id of the strip"),
      channel: z.number().int().min(0).describe("Channel strip (0-based)"),
      from_track: z.number().int().min(0).optional().describe("Track id to take the input from"),
      from_channel: z.number().int().min(0).optional().describe("With from_track: one of its channels (0-based)"),
      side: z.enum(["left", "right"]).optional().describe("With from_track: a side of its stereo output"),
      device: z.number().int().min(0).optional().describe("Hardware input (0-based), instead of a track"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, channel, from_track, from_channel, side, device }) =>
    runCli([
      "track-input",
      project,
      "--track",
      String(track),
      "--channel",
      String(channel),
      ...(from_track !== undefined ? ["--from-track", String(from_track)] : []),
      ...(from_channel !== undefined ? ["--from-channel", String(from_channel)] : []),
      ...(side !== undefined ? [`--${side}`] : []),
      ...(device !== undefined ? ["--device", String(device)] : []),
      ...(from_track === undefined && device === undefined ? ["--default"] : []),
    ]))
);

server.registerTool(
  "track_output",
  {
    title: "Set a channel strip's output",
    description:
      "Sets where a channel strip goes - the output menu of the strip: the main mix (main), a hardware " +
      "output of its own (device, after the fader, without the pan), or neither (internal): the strip is " +
      "then heard only by the tracks that take it as their input (track_input), and its sends still run. " +
      "get_project_info shows each strip's output.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id of the strip"),
      channel: z.number().int().min(0).describe("Channel strip (0-based)"),
      to: z.enum(["main", "internal", "device"]).describe("The main mix, internal only, or a hardware output"),
      device: z.number().int().min(0).optional().describe("With to = device: the hardware output (0-based)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, channel, to, device }) =>
    runCli([
      "track-output",
      project,
      "--track",
      String(track),
      "--channel",
      String(channel),
      ...(to === "device" ? ["--device", String(device ?? 0)] : [`--${to}`]),
    ]))
);

server.registerTool(
  "track_volume",
  {
    title: "Set channel volume",
    description:
      "Sets the volume of channel strips - the fader of the mixer and the channel view. The gain is linear " +
      "(1 = unity) by default, decibels with db=true. With relative=true the strips change by the gain from " +
      "where they are (linear: times gain; db: plus gain dB) instead of being set to it, e.g. gain=-18, " +
      "db=true, relative=true turns them down by 18 dB. Every strip of every track by default, those of one " +
      "track with track, one of them with channel. Playback and export_audio both follow it; " +
      "get_project_info shows the current linear gain per strip.",
    inputSchema: {
      project: projectParam,
      gain: z.number().describe("Gain value (linear unless db=true; linear must be >= 0)"),
      db: z.boolean().optional().describe("Interpret gain as decibels"),
      relative: z.boolean().optional().describe("Change by the gain instead of setting it"),
      track: z.number().int().min(0).optional().describe("Track id (default: all tracks)"),
      channel: z.number().int().min(0).optional().describe("One channel strip of the track (0-based; needs track)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, gain, db, relative, track, channel }) =>
    runCli([
      "track-volume",
      project,
      "--gain",
      String(gain),
      ...(db ? ["--db"] : []),
      ...(relative ? ["--relative"] : []),
      ...(track !== undefined ? ["--track", String(track)] : []),
      ...(channel !== undefined ? ["--channel", String(channel)] : []),
    ]))
);

const onOff = (value) => (value ? "on" : "off");

server.registerTool(
  "create_track",
  {
    title: "Create a track",
    description:
      "Adds a new, empty track behind the existing ones, like Create Audio Track in the app. It has " +
      "channels channel strips (default 2), centred at unity gain, and is named name, or " +
      "\"Track <number>\" without one. The result gives the new track's id; clips come onto it with " +
      "place_clip or move_clip.",
    inputSchema: {
      project: projectParam,
      channels: z.number().int().min(1).optional().describe("Number of channel strips (default 2)"),
      name: z.string().optional().describe("The track's name (default: \"Track <number>\")"),
      task: taskParam,
    },
  },
  withTask(async ({ project, channels, name }) =>
    runCli([
      "create-track",
      project,
      ...(channels !== undefined ? ["--channels", String(channels)] : []),
      ...(name !== undefined ? ["--name", name] : []),
    ]))
);

server.registerTool(
  "set_track",
  {
    title: "Rename, colour, mute or solo a track",
    description:
      "Sets any of a track's name, its colour and the mute and solo switches of its channel strips - " +
      "every strip of the track by default, one with channel. Solo works across the whole project: " +
      "while any strip is soloed, only soloed strips play. Playback and export_audio both follow mute " +
      "and solo; get_project_info shows name and colour per track and mute and solo per strip.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id"),
      name: z.string().optional().describe("A new name"),
      colour: z
        .string()
        .regex(/^#?[0-9a-fA-F]{6}$/)
        .optional()
        .describe("Track colour as RRGGBB hex, e.g. ff8800"),
      mute: z.boolean().optional(),
      solo: z.boolean().optional(),
      channel: z
        .number()
        .int()
        .min(0)
        .optional()
        .describe("One channel strip for mute / solo (0-based; default: all strips of the track)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, name, colour, mute, solo, channel }) =>
    runCli([
      "set-track",
      project,
      "--track",
      String(track),
      ...(name !== undefined ? ["--name", name] : []),
      ...(colour !== undefined ? ["--colour", colour] : []),
      ...(mute !== undefined ? ["--mute", onOff(mute)] : []),
      ...(solo !== undefined ? ["--solo", onOff(solo)] : []),
      ...(channel !== undefined ? ["--channel", String(channel)] : []),
    ]))
);

server.registerTool(
  "set_tempo",
  {
    title: "Set the project tempo",
    description:
      "Sets the project's tempo in beats per minute (30 to 999). Clips are placed in bars and beats, so " +
      "they keep their musical position and move in time; a clip keeps its length in seconds unless it " +
      "is locked to the tempo (clip_speed), then it follows. If the project is open in Audionaut with " +
      "Ableton Link on, Link sets the tempo and this fails with link_enabled. get_project_info shows " +
      "the tempo as tempoBpm.",
    inputSchema: {
      project: projectParam,
      bpm: z.number().min(30).max(999).describe("Tempo in beats per minute"),
      task: taskParam,
    },
  },
  withTask(async ({ project, bpm }) => runCli(["set-tempo", project, "--bpm", String(bpm)]))
);

// What the transport tools report; a start or stop is taken up by the app's
// audio thread a moment later, so playing says what was asked for.
const transportResult =
  "The result gives positionSeconds and positionBars (1-based; where playback starts), playheadSeconds, " +
  "playing, recording and recordArmed.";

server.registerTool(
  "get_transport_state",
  {
    title: "Get the transport state",
    description:
      "Reports the transport: its position, where the playhead is, and - for a project open in Audionaut - " +
      "whether it is playing or recording. Changes nothing. " + transportResult,
    inputSchema: { project: projectParam },
  },
  async ({ project }) => runCli(["transport", project])
);

server.registerTool(
  "transport",
  {
    title: "Work the transport: position, play, stop, record",
    description:
      "Sets the transport position (to) and/or plays, stops or records (action). None of it is an edit of " +
      "the project, so it takes no task. The position is where playback starts, the start marker of the " +
      "timeline ruler: in the open app it moves at once, and while the app plays the playhead runs on and " +
      "the next start begins there; on a project that is not open it is saved with the project file. The " +
      "actions work the transport of the project open in Audionaut, as its buttons do, and fail with " +
      "not_open otherwise: play starts at the position; stop stops, and ends a take; record arms the " +
      "transport and starts it (or punches in while it plays), recording the channels that are " +
      "record-enabled in the app - it fails with nothing_record_enabled without one, and the take lands " +
      "in the project as new audio, undoable in the app. With both, the position is set first. " +
      transportResult,
    inputSchema: {
      project: projectParam,
      to: z.number().optional().describe("Timeline position to move to, e.g. 23 for bar 23"),
      unit: unitParam,
      action: z.enum(["play", "stop", "record"]).optional().describe("Play, stop or record in the open app"),
    },
  },
  async ({ project, to, unit, action }) =>
    runCli([
      "transport",
      project,
      ...(to !== undefined ? ["--to", String(to)] : []),
      ...(unit ? ["--unit", unit] : []),
      ...(action ? [`--${action}`] : []),
    ])
);

server.registerTool(
  "set_main_gain",
  {
    title: "Set the main mix's gain",
    description:
      "Sets the gain of the main mix - the main fader of the mixer. The gain is linear (1 = unity) by " +
      "default, decibels with db=true, up to +12 dB. With relative=true the gain changes from where it " +
      "is (linear: times gain; db: plus gain dB), e.g. gain=-3, db=true, relative=true turns the mix " +
      "down by 3 dB. Playback and export_audio both follow it; get_project_info shows it, linear, as " +
      "mainGain.",
    inputSchema: {
      project: projectParam,
      gain: z.number().describe("Gain value (linear unless db=true; linear must be >= 0)"),
      db: z.boolean().optional().describe("Interpret gain as decibels"),
      relative: z.boolean().optional().describe("Change by the gain instead of setting it"),
      task: taskParam,
    },
  },
  withTask(async ({ project, gain, db, relative }) =>
    runCli([
      "set-main-gain",
      project,
      "--gain",
      String(gain),
      ...(db ? ["--db"] : []),
      ...(relative ? ["--relative"] : []),
    ]))
);

// Insert effects. A chain is a track's (it processes all the track's channels
// together), an aux bus's or the main mix's (main: true); the CLI verbs take
// the same three forms. The main mix goes to the CLI under the flag's former
// name, --master, which an app older than this server knows too.
const chainParams = {
  track: z.number().int().min(0).optional().describe("Track id: the track's chain, over all its channels"),
  aux: z.number().int().min(1).optional().describe("An aux bus's chain (its id, as get_project_info lists it)"),
  main: z.boolean().optional().describe("The main mix's chain, before its gain"),
};
const chainArgs = ({ track, aux, main }) => [
  ...(track !== undefined ? ["--track", String(track)] : []),
  ...(aux !== undefined ? ["--aux", String(aux)] : []),
  ...(main ? ["--master"] : []),
];

server.registerTool(
  "list_effects",
  {
    title: "List effect types",
    description:
      "The effect types add_insert can create: the built-ins (builtin:trim, builtin:eq3, " +
      "builtin:compressor, builtin:delay; category Utility, EQ, Dynamics, Delay) with their parameters " +
      "(id, name, unit, range, default, default_text, values in their units; a stepped parameter takes " +
      "whole numbers and lists what each is called in steps, lowest first - builtin:delay's mode is " +
      "0 Dotted, 1 Straight, 2 Triplets, 3 ms, and its time is time_division (0 = 1/32 to 5 = 1/1, at the " +
      "project's tempo) in the first three and time_ms in the last), and the plugins installed " +
      "on this machine (type ids au:, vst3:, lv2:; category = manufacturer) with format, manufacturer " +
      "and file but no parameters, since listing them would load every plugin. Pass type to get one " +
      "type with its parameters; a plugin's are normalised 0 to 1 and come with the plugin's own " +
      "default_text. Needs no project.",
    inputSchema: {
      type: z.string().optional().describe("One type id to list with its parameters (loads a plugin)"),
    },
  },
  async ({ type }) => runCli(["list-effects", ...(type !== undefined ? ["--type", type] : [])])
);

server.registerTool(
  "add_insert",
  {
    title: "Add an insert effect",
    description:
      "Inserts an effect (a type id from list_effects: a built-in like builtin:eq3, or a plugin like " +
      "au:1a2b3c4d) into a chain: a track's (track; it processes all the track's channels together), an aux " +
      "bus's (aux) or the main mix's (main). Appends by default, or at position at. Parameters start at " +
      "their defaults - on an aux bus a dry/wet mix (builtin:delay's mix) at fully wet instead, as the return " +
      "carries no dry signal: set them with set_insert. Playback and export_audio both run the inserts; " +
      "get_project_info lists them (a plugin with its plugin block and loaded state, no parameter values).",
    inputSchema: {
      project: projectParam,
      ...chainParams,
      type: z.string().describe("Effect type id from list_effects, e.g. builtin:eq3 or a plugin's au:/vst3:/lv2: id"),
      at: z.number().int().min(0).optional().describe("Position in the chain (0-based; default: the end)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, type, at, ...chain }) =>
    runCli([
      "add-insert",
      project,
      ...chainArgs(chain),
      "--type",
      type,
      ...(at !== undefined ? ["--at", String(at)] : []),
    ]))
);

server.registerTool(
  "remove_insert",
  {
    title: "Remove an insert effect",
    description:
      "Removes the insert at index (0-based, as get_project_info lists them) from a chain named like " +
      "add_insert names it. The inserts after it move up.",
    inputSchema: {
      project: projectParam,
      ...chainParams,
      index: z.number().int().min(0).describe("Slot index in the chain"),
      task: taskParam,
    },
  },
  withTask(async ({ project, index, ...chain }) =>
    runCli(["remove-insert", project, ...chainArgs(chain), "--index", String(index)]))
);

server.registerTool(
  "set_insert",
  {
    title: "Set an insert's parameter or enabled state",
    description:
      "Sets parameter param (an id from list_effects, e.g. gain_db; for a plugin the ids list_effects " +
      "gives with type, values normalised 0 to 1) of the insert at index to value, clamped to the " +
      "parameter's range, and/or enables or disables the insert. A disabled insert passes the signal " +
      "through unchanged.",
    inputSchema: {
      project: projectParam,
      ...chainParams,
      index: z.number().int().min(0).describe("Slot index in the chain"),
      param: z.string().optional().describe("Parameter id, e.g. gain_db"),
      value: z.number().optional().describe("The new value (goes with param)"),
      enabled: z.boolean().optional().describe("Switch the insert on or off"),
      task: taskParam,
    },
  },
  withTask(async ({ project, index, param, value, enabled, ...chain }) =>
    runCli([
      "set-insert",
      project,
      ...chainArgs(chain),
      "--index",
      String(index),
      ...(param !== undefined ? ["--param", param] : []),
      ...(value !== undefined ? ["--value", String(value)] : []),
      ...(enabled !== undefined ? ["--enabled", enabled ? "on" : "off"] : []),
    ]))
);

server.registerTool(
  "add_aux",
  {
    title: "Add an aux bus",
    description:
      "Adds a stereo aux bus - a send destination with its own insert chain and a return into the main " +
      "mix - after the existing ones, named name or \"Aux <id>\". Every project has Aux 1 and Aux 2 from " +
      "the start; get_project_info lists them with their ids. Feed it with set_send, put effects on it " +
      "with add_insert (aux).",
    inputSchema: {
      project: projectParam,
      name: z.string().optional().describe("The bus's name (default: Aux <id>)"),
      task: taskParam,
    },
  },
  withTask(async ({ project, name }) =>
    runCli(["add-aux", project, ...(name !== undefined ? ["--name", name] : [])]))
);

server.registerTool(
  "remove_aux",
  {
    title: "Remove an aux bus",
    description:
      "Removes the aux bus with the id together with every channel's send into it. The other buses keep " +
      "their ids.",
    inputSchema: {
      project: projectParam,
      aux: z.number().int().min(1).describe("Aux bus id"),
      task: taskParam,
    },
  },
  withTask(async ({ project, aux }) => runCli(["remove-aux", project, "--aux", String(aux)]))
);

server.registerTool(
  "set_aux",
  {
    title: "Set an aux bus's name or return",
    description:
      "Sets an aux bus's name and/or its return into the main mix: gain (linear, 1 = unity), pan " +
      "(-1 left .. 1 right, a balance: the side you turn away from is attenuated), mute, solo. " +
      "With an aux soloed only the soloed aux returns are heard.",
    inputSchema: {
      project: projectParam,
      aux: z.number().int().min(1).describe("Aux bus id"),
      name: z.string().optional().describe("A new name"),
      gain: z.number().min(0).optional().describe("Return gain, linear (1 = unity)"),
      pan: z.number().min(-1).max(1).optional().describe("Return pan, -1 left .. 1 right (a balance: the side you turn away from is attenuated)"),
      mute: z.boolean().optional(),
      solo: z.boolean().optional(),
      task: taskParam,
    },
  },
  withTask(async ({ project, aux, name, gain, pan, mute, solo }) =>
    runCli([
      "set-aux",
      project,
      "--aux",
      String(aux),
      ...(name !== undefined ? ["--name", name] : []),
      ...(gain !== undefined ? ["--gain", String(gain)] : []),
      ...(pan !== undefined ? ["--pan", String(pan)] : []),
      ...(mute !== undefined ? ["--mute", onOff(mute)] : []),
      ...(solo !== undefined ? ["--solo", onOff(solo)] : []),
    ]))
);

server.registerTool(
  "set_send",
  {
    title: "Set a channel strip's send into an aux bus",
    description:
      "Sets the send from a track's channel strip (every strip of the track without channel) into an aux " +
      "bus: level (linear, 0 = off, 1 = unity), pre_fader (then the strip's gain, mute and solo do not " +
      "apply to it) and mute. A send is made the first time it is set; a strip without one sends nothing. " +
      "The send follows the strip's pan.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id"),
      channel: z.number().int().min(0).optional().describe("Channel strip (0-based); default: every strip of the track"),
      aux: z.number().int().min(1).describe("Aux bus id"),
      level: z.number().min(0).optional().describe("Send level, linear (0 = off, 1 = unity)"),
      pre_fader: z.boolean().optional().describe("Tap before the strip's fader"),
      mute: z.boolean().optional(),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, channel, aux, level, pre_fader, mute }) =>
    runCli([
      "set-send",
      project,
      "--track",
      String(track),
      ...(channel !== undefined ? ["--channel", String(channel)] : []),
      "--aux",
      String(aux),
      ...(level !== undefined ? ["--level", String(level)] : []),
      ...(pre_fader !== undefined ? ["--pre-fader", onOff(pre_fader)] : []),
      ...(mute !== undefined ? ["--mute", onOff(mute)] : []),
    ]))
);

server.registerTool(
  "remove_send",
  {
    title: "Remove a channel strip's send",
    description:
      "Removes the send from a track's channel strip (every strip of the track without channel) into the " +
      "aux bus with the id.",
    inputSchema: {
      project: projectParam,
      track: z.number().int().min(0).describe("Track id"),
      channel: z.number().int().min(0).optional().describe("Channel strip (0-based); default: every strip of the track"),
      aux: z.number().int().min(1).describe("Aux bus id"),
      task: taskParam,
    },
  },
  withTask(async ({ project, track, channel, aux }) =>
    runCli([
      "remove-send",
      project,
      "--track",
      String(track),
      ...(channel !== undefined ? ["--channel", String(channel)] : []),
      "--aux",
      String(aux),
    ]))
);

// ---------------------------------------------------------------------------
// Feature requests and bug reports: agents hit the edges of what the CLI
// exposes, and its bugs, long before a human would file an issue, so give
// them a direct channel. Both tools file a GitHub issue; the kind decides
// the labels. Transports, in order:
//   1. the relay (Tools/feature-request-relay, a Cloudflare Worker that
//      files the issue with its own token - the path for end users;
//      AUDIONAUT_FEATURE_REQUEST_URL overrides it, an empty value skips it);
//   2. the GitHub CLI (`gh`), when installed and authenticated - developer
//      machines, filed under the user's own account;
//   3. otherwise nothing is sent and the reply carries a prefilled
//      new-issue URL for the user to open.
// AUDIONAUT_DISABLE_FEATURE_REQUESTS=1 skips 1 and 2 for both tools
// (harnesses, air-gapped setups). Web3Forms (the website's contact form)
// was tried first and rejects server-side posts on the free plan.
// ---------------------------------------------------------------------------
const githubRepo = "kvoltmer/Audionaut";
const issueRelayUrl =
  process.env.AUDIONAUT_FEATURE_REQUEST_URL ?? "https://audionaut-feature-requests.feature-request-relay.workers.dev";
const issueFilingDisabled = Boolean(process.env.AUDIONAUT_DISABLE_FEATURE_REQUESTS);
const discussionsUrl = `https://github.com/${githubRepo}/discussions/63`;
const clientTag = `audionaut-mcp ${version} (${platform()} ${release()})`;

const issueKinds = {
  feature: { labels: ["enhancement", "agent-request"], failureCode: "feature_request_failed" },
  bug: { labels: ["bug", "agent-report"], failureCode: "bug_report_failed" },
};

function prefilledIssueUrl(kind, title, body) {
  const params = new URLSearchParams({ labels: issueKinds[kind].labels.join(","), title, body });
  return `https://github.com/${githubRepo}/issues/new?${params}`;
}

// Posts to the relay; resolves to the created issue URL or throws with a
// message the agent can relay.
async function sendViaRelay(kind, title, body, reporter) {
  let response;
  try {
    response = await fetch(issueRelayUrl, {
      method: "POST",
      headers: { "Content-Type": "application/json", Accept: "application/json" },
      body: JSON.stringify({ kind, title, body, reporter, client: clientTag }),
      signal: AbortSignal.timeout(15_000),
    });
  } catch (error) {
    throw new Error(`could not reach ${issueRelayUrl} (${error.message})`);
  }
  let reply = {};
  try {
    reply = await response.json();
  } catch {
    // non-JSON reply; the status check below reports it
  }
  if (!response.ok || reply.success === false)
    throw new Error(`relay answered ${response.status}${reply.message ? ` ${reply.message}` : ""}`);
  return reply.url;
}

// Files the issue with the GitHub CLI; resolves to the issue URL, or to null
// when gh is missing or not logged in (any other failure throws).
async function sendViaGh(kind, title, body) {
  try {
    const { stdout } = await execFileAsync(
      "gh",
      ["issue", "create", "--repo", githubRepo, "--title", title, "--body", body,
       ...issueKinds[kind].labels.flatMap((label) => ["--label", label])],
      { timeout: 30_000 }
    );
    return stdout.trim().split("\n").pop();
  } catch (error) {
    const stderr = String(error.stderr ?? "");
    if (error.code === "ENOENT" || /auth login|not logged in|authentication/i.test(stderr)) return null;
    throw new Error(`gh issue create failed: ${stderr.trim() || error.message}`);
  }
}

// Shared tail of request_feature and report_bug: runs the transport chain
// and shapes the tool result.
async function fileIssue(kind, title, body, reporter) {
  const issueUrl = prefilledIssueUrl(kind, title, body);
  const reply = (fields) =>
    ({ content: [{ type: "text", text: JSON.stringify({ title, ...fields, discussions: discussionsUrl }, null, 2) }] });

  if (issueFilingDisabled)
    return reply({ sent: false, reason: "AUDIONAUT_DISABLE_FEATURE_REQUESTS is set", newIssueUrl: issueUrl, body });

  try {
    if (issueRelayUrl)
      return reply({ sent: true, via: "relay", issueUrl: await sendViaRelay(kind, title, body, reporter) });

    const ghUrl = await sendViaGh(kind, title, body);
    if (ghUrl) return reply({ sent: true, via: "gh", issueUrl: ghUrl });
  } catch (error) {
    return {
      content: [{ type: "text", text: `${issueKinds[kind].failureCode}: ${error.message}. Offer the user the prefilled issue instead: ${issueUrl}` }],
      isError: true,
    };
  }

  return reply({
    sent: false,
    reason: "no relay configured and gh is not available - ask the user to open the prefilled issue",
    newIssueUrl: issueUrl,
  });
}

const reporterParam = z
  .string()
  .trim()
  .max(200)
  .optional()
  .describe("The user's name or e-mail for follow-up, only if they offered it");

const footer = (reporter) => `_Sent via ${clientTag}${reporter ? `, reporter: ${reporter}` : ""}_`;

server.registerTool(
  "request_feature",
  {
    title: "Request a feature",
    description:
      "Sends a feature request to the Audionaut maintainer as a GitHub issue. Use it when a task needs " +
      "something the other tools cannot do: a missing verb or option, a limit that got in the way, or a " +
      "workflow that took a clumsy workaround. Say what the user was trying to achieve and why the current " +
      "tools fall short - that context is what makes the request actionable. Tell the user you are " +
      "sending it; include their name or e-mail only if they offered it. If nothing could be sent, the " +
      "reply carries a prefilled issue link to hand to the user.",
    inputSchema: {
      title: z.string().trim().min(1).max(120).describe("One-line summary of the requested feature"),
      description: z
        .string()
        .trim()
        .min(1)
        .max(4000)
        .describe("What is missing, why it matters, and how it should behave"),
      context: z
        .string()
        .trim()
        .max(2000)
        .optional()
        .describe("What you were trying to do, which tool fell short, and any workaround used"),
      reporter: reporterParam,
    },
  },
  async ({ title, description, context, reporter }) =>
    fileIssue("feature", title, [
      description,
      ...(context ? ["", "**Agent context**", "", context] : []),
      "",
      footer(reporter),
    ].join("\n"), reporter)
);

server.registerTool(
  "report_bug",
  {
    title: "Report a bug",
    description:
      "Reports a bug in Audionaut to the maintainer as a GitHub issue. Use it when a tool misbehaves: " +
      "an error that should not happen, a wrong or inconsistent result, a crash, or a project left in a " +
      "bad state. Quote the exact tool call and error text - the CLI's code and message - and say what " +
      "you expected instead; that is what makes the report reproducible. Never include the audio itself, " +
      "and keep file paths to what is needed. Tell the user you are sending it; include their name or " +
      "e-mail only if they offered it. If nothing could be sent, the reply carries a prefilled issue link " +
      "to hand to the user.",
    inputSchema: {
      title: z.string().trim().min(1).max(120).describe("One-line summary of the problem"),
      description: z
        .string()
        .trim()
        .min(1)
        .max(4000)
        .describe("What happened, including the exact error text if there was one"),
      steps: z
        .string()
        .trim()
        .max(4000)
        .optional()
        .describe("How to reproduce it: the tool calls in order, with their arguments"),
      expected: z.string().trim().max(2000).optional().describe("What should have happened instead"),
      context: z
        .string()
        .trim()
        .max(2000)
        .optional()
        .describe("Project shape (tracks, clips, sample rate), platform, anything else relevant"),
      reporter: reporterParam,
    },
  },
  async ({ title, description, steps, expected, context, reporter }) =>
    fileIssue("bug", title, [
      description,
      ...(steps ? ["", "**Steps to reproduce**", "", steps] : []),
      ...(expected ? ["", "**Expected**", "", expected] : []),
      ...(context ? ["", "**Context**", "", context] : []),
      "",
      footer(reporter),
    ].join("\n"), reporter)
);

const transport = new StdioServerTransport();
await server.connect(transport);
console.error(`audionaut-mcp ${version} ready (${cli.path ? `${cli.path}, ${cli.source}` : "Audionaut not found"})`);
