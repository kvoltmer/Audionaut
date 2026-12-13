# TODO

## Stem separation

- [ ] **Decide what to do about the research-only weights** before a
  release ships the feature:
  - The audionaut.app mirror redistributed the weights - taken down
    2026-09-02 (removed from the Space; the staged copies in the web
    repo's `docs/models/` and `site/models/` are deleted too). The app's
    fallback URL stays in place but is dormant: a download simply fails
    over to it and reports both hosts if Hugging Face is also unreachable,
    and the hidden `[download-mirror]` test will fail until something is
    served there again.
  - Downloading on first use points users at the weights without
    redistributing them ourselves (what UVR, demucs.cpp's own site and
    others do), but a consumer app steering users to research-only weights
    is still a judgement call - and App Store review may ask.
  - Alternatives with genuinely permissive weights are thin: Spleeter's
    models are MIT (lower quality); Open-Unmix weights are CC-BY-NC.
    Training our own htdemucs on licensed data is the clean long-term fix.
  - Adds to the LICENSE.md commercial-licensing blockers alongside
    Ableton Link (GPL).
- [ ] Long clips: the separator holds the whole clip and all stems in
  memory, so clips are capped at 10 minutes. Stream longer clips through
  the segmenter in windows.

## Build / tooling

- [ ] **One static library for the CMake tests and the CLI.** With
  `AUDIONAUT_BUILD_CLI=ON` (the default) `Audionaut/Catch2Tests/CMakeLists.txt`
  compiles every engine source twice, once for `AudionautTests` and once for
  `audionaut-cli`. Build the shared sources once as a static library and link
  both targets against it. Per push, CI would go from 8 full compiles to 5:
  macOS 2→1, Linux tests 2→1, Windows 3→2, Makefile stays at 1. CMake only:
  the app keeps building from the Projucer projects, and the in-app CLI/MCP
  verbs are compiled into the app as before. Both targets already share
  `AUDIONAUT_HEADLESS`. What differs is `CURRENT_SOURCE_DIR` (tests only) and
  `GA4_MEASUREMENT_ID` (CLI only, kept out of the tests on purpose so they can
  never create an analytics destination). Those have to stay on the
  executables and must not move into the library.

## Agent access — follow-ups

- [ ] **Commands still needing CLI/MCP exposure** (collected 2026-08-27, in
  rough priority order; engine APIs exist unless noted):

  *Clip / arrangement editing*
  - `duplicate-clip` — GUI's Duplicate (Cmd+D) lives in `MainComponent::duplicate()`;
    engine equivalent needs a look.

  *Track operations*
  - `create-track` — GUI's Create Audio Track dialog; verb takes `--channels`,
    `--name`. `move-clip --to-track new` already makes a track for the clip
    it moves; what is missing is an empty track of a given width and name.
  - `set-track` — mute/solo per channel, rename, colour (pan and gain exist
    as `track-pan` / `track-volume`).
  - `copy-channels-to-new-track` —
    `AudioTrackContainer::copySelectedChannelsToNewTrack`, which the channel
    view calls for the selected channels.

  *Project-level*
  - `set-tempo` — `TempoProvider::setTempo` + save.
  - `set-master-gain`.

  Deliberately excluded: transport/view/window commands (play, loop, zoom,
  snap, fullscreen, browsers — meaningless headless) and undo: on a project
  file there is no history between invocations (every verb saves at once),
  and on a document open in the app a verb's edit is an undo step the user
  takes back there.

## Follow-ups surfaced by the coverage work

- [ ] **Re-measure the engine coverage and fill the gaps in the model
  core.** The figures are from the 2026-08-09 baseline and have not been
  measured again: `Engine/Selection/SelectionManager.cpp` 0% (141 lines,
  pure state logic with no external dependency; `SelectionTests.cpp` has
  been added since), `Engine/Group` 56% and `Engine/Region` 53% (~1,100
  uncovered lines between them, the multitrack model core).

## Playback / time stretch — follow-ups (found 2026-09-21 in PR #105)

- [ ] **End-of-clip re-priming of stretched clips (DSP spike at every
  stretched clip end).** A Stretch-mode voice runs out of input about
  0.1 s before its timeline end: the stretcher pulls its look-ahead
  (`RubberBandStretchBackend::primeInputLength`, ~6,744 source samples at
  ratio 1.31) ahead of the output, so the reader hits EOF and the transport
  reports the stream finished while the clip's audible range still
  intersects the transport. `PlayListScheduler::process` then sees a
  non-playing voice inside an audible clip and re-schedules it every block
  until the remaining duration drops below a block - each restart a seek
  plus an in-block `StretchAudioSource::prime` (8 primes at 512-sample
  blocks, 31 at 128 - measured with a `std::cout` in `prime()`; the
  `[snapshot]` scenario in `LoopStandbyTests.cpp` had to end its bounce
  before the clip end to keep its prime counts clean). Fix candidates: let
  the voice keep rendering the stretcher's buffered tail after the reader's
  EOF (`ClipTransportSource::hasStreamFinished` should account for the
  look-ahead the stretcher still holds), or have the scheduler stop
  restarting a voice that ended less than a look-ahead before the clip's
  end. Re-pitch clips are unaffected.
  - Related, not defects to fix: Rubber Band R3's real-time output count
    wanders by a few samples per second after every prime (direction
    differs per prime; two renders restarted at different points slide
    apart ~17 samples over 0.75 s - compare short windows in tests), and its
    start alignment after a prime is off by 20-35 samples at 128-sample
    blocks (the in-block restart is worse than the standby one).
- [ ] **Publish the playback benchmark page.** The "Performance" page is
  drafted in the website repo (`Audionaut-Web/docs/performance.md`,
  uncommitted) with the numbers of the 1.7.0 release build (M5,
  2026-10-25, hidden `[playback][bench]` scenario): plain stereo tracks at
  128 samples 8 → 0.4, 16 → 0.7, 32 → 1.5, 64 → 3.0 % of the callback
  budget, linear, no overruns at any buffer size. Decision 2026-10-25: not
  published while eight time-stretched stereo tracks hit 100 % of the
  callback - gated on the next item. After it, re-run the bench, refresh
  the page's numbers and "Last run" line, and publish.
  - Left on the plain-track path, all linear: each mono voice decodes and
    resamples every channel of its file and keeps one (O(ch²) for
    multichannel recordings); `ClipResamplingSource` interpolates even at
    ratio 1.0; gain and fade-in still multiply once steady.
- [ ] **Profiling and optimisation round on time-stretched playback.**
  Goal: eight stretched stereo tracks (Rubber Band R3, ×0.9) stay under
  budget at 128 samples, including the 99th percentile, so the Performance
  page can go live. Today (1.7.0, M5, 128 samples) 8 tracks = 56 % mean,
  225 % p99, 3446 overruns in 20 s; 4 tracks = 27 % mean, 111 % p99, 264
  overruns. The mean is what R3 costs per track (7–8 % each, flat across
  buffer sizes), the p99 is the hop structure: the stretcher produces
  output in hops of its window size, so one callback pays for a whole hop
  while its neighbours pay nothing, and at ≤ 128 samples a hop is several
  callbacks' worth of budget. Steps:
  - Profile one stretched voice in the bench harness (Instruments, Time
    Profiler on the callback thread): how much is R3 itself, how much is
    `StretchAudioSource` / `ClipResamplingSource` / dynamics around it, and
    whether anything allocates or locks on the way (the standby lane and
    the prime path were the last offenders).
  - Flatten the bursts: render each stretched voice ahead on a worker
    thread into a FIFO the callback only drains (clip positions are known,
    so the lookahead can be a few hundred ms; seek, loop wrap and the
    clip-end re-prime - the item above - need a flush-and-refill path), or
    at least drive R3 in constant small chunks instead of letting it hop.
  - Halve the mean structurally: a voice is one channel, but its
    `ClipTransportSource` builds the `StretchAudioSource` with the file's
    channel count (`VoiceSource.cpp` passes `reader->numChannels`), so a
    stereo clip on a stereo track runs two R3 instances of two channels
    each - four channel-stretches for two output channels, and the same
    again for the resampler. One stretcher per clip shared by its voices
    (or a voice that stretches only its own channel) removes half the
    work, and more for multichannel files.
  - Lower the mean further with R3's cheaper options, measured against
    the stretch quality tests: `OptionWindowShort`, `OptionPitchHighSpeed`,
    `OptionChannelsTogether` once a stretcher sees both channels, and
    `OptionEngineFaster` (R2) as the fallback for many tracks. Today the
    backend sets `OptionEngineFiner | OptionProcessRealTime |
    OptionThreadingNever`.
  - Re-run `[playback][bench]` after each step, keep the before/after table
    in the PR, then refresh and publish the Performance page.

- [ ] **Double-precision mixing as an engine preference.** The renderer is
  a template and `AudioBusRenderer<double>` is instantiated (kept in the
  parallel-rendering branch as a compile check: the voice add and the
  recorder call convert under `if constexpr`), but nothing constructs it;
  the factory, `AudioBusInterface` and the tests all use the float
  variant. To offer it: a `Preferences` key ("Processing precision",
  Settings → Audio, next to the thread count) read by `AudiumFactory`,
  which builds the float or the double renderer; `AudioBusInterface`
  holds the renderer behind a sample-type-agnostic interface (or becomes
  a template itself) so `PlayListScheduler`, the exporter and the strips
  do not care; the device callback stays float, so the bus converts the
  input block on entry and the output block on exit (bus channels, partials,
  gain, pan and the master sum are then double); voices and the recorder
  stay float, the conversions are already in `renderTrack`. Effects
  (`docs/plans/effects/plan.md`) would need `process` for both sample
  types, which juce_dsp provides. Test: the same session rendered float
  and double matches within float precision, bit-identical for any worker
  count within one precision; bench the cost (memory doubles for the bus
  buffers, SIMD width halves).

- [ ] **Record another track's output (track-to-track recording).** Phase 8
  of `docs/plans/effects/plan.md` (section 1.10); the parallel renderer did
  the groundwork: every track is a job, and after its job the post-gain
  signal is in its bus channels and the panned stereo partial in
  `trackOutput`, both readable by another job behind a barrier. Missing:
  - an input source on `AudioChannelData` next to `inputChannel`: device
    channel, or a track's channel, or the L/R of a track's stereo output
    (scalars, two optional JSON keys; `commitChannelData`, the channel undo
    action and the strip's input selector extend as they are; removing a
    track resets the channels that point at it in the same snapshot);
  - job levels in `buildJobTable`: no track input = level 0, fed only by
    level 0 = level 1, ...; stage A runs one fork-join per level (an extra
    barrier only when used), the cost sort stays within a level; a cycle
    leaves a track unassigned, it reads silence and sets a flag for the UI;
  - the source switch in `renderInput`: the source track's bus channel
    (post-gain, pre-pan) for a mono patch, its partial for a stereo tap,
    instead of the device block; recorder, disk thread and take placement
    unchanged;
  - placement: a track-sourced take is generated in the same block for the
    block's position, so it lands exactly; a device take is late by the
    round trip (uncompensated today). Give the recorder a per-source offset
    now, so phase 4 (PDC) can subtract the source's pre-fader delay instead;
  - "internal only" as a third output next to main and direct out, so a
    source track feeds only the tracks that record it (mute would silence
    the recording too);
  - strip input menu Tracks >, routing indicator, cycle warning; CLI
    `track-input --track B --channel 0 --from-track A [--from-channel 0 |
    --left | --right]`, MCP tool, `info`;
  - tests: A's clip recorded onto B equals A's samples at the same position
    (0 and 3 workers); A -> B -> C chain; cycle silent and flagged;
    internal-only keeps A out of the mix; undo restores the routing. The
    serial bounce runs the levels in order, nothing new there.
  Engine side ~1 day, surfaces and tests 1-2 more; own branch after
  feature/parallel-rendering, independent of the effect phases.

## Mixer — follow-ups (found 2026-10-31 in PR #249)

- [ ] **Render a mono main mix like the stereo one and fold to mono at the
  very end.** Today a one-channel output (mono device, mono bounce) takes
  its own path through `AudioBusRenderer`: the bus channels sum unpanned
  into the main mix in `renderMaster`, the sends tap them unpanned on both
  sides (`tapSends`), the aux return ignores its balance and contributes
  its first side, and the mono mix runs through the master chain as two
  identical channels. That is a second set of rules to keep in step with
  the stereo path (pan law, send taps, aux balance, soon PDC and the
  per-track block). Instead render every main mix as the stereo one -
  `panIntoPartial`, the post-fader taps from the panned block, stage B
  with balance, dry gain, aux returns, master inserts and gain - and fold
  the finished stereo mix to one channel as the last step before the
  output block (and decide the fold: (L + R) / 2 keeps a centred source at
  its level, L + R keeps a hard-panned one). `monoMain` then disappears
  from `BlockContext`, `tapSends` loses its pan branch, `auxGainOf` goes,
  and the mono scenarios in `InsertRenderTests` and `SendRenderTests`
  state the fold instead of the unpanned sum. A stem export stays as it
  is: its outputs are the dry bus channels.

- [ ] **Refactor `AudioBusRenderer`: simplify by encapsulating.** The class
  has grown into the one place that does everything per block (355 + 853
  lines, 2026-11-02): mixer state and its lock-free commands, the job table
  and voice buckets, the per-worker scratch buffers, the stage A track
  render (input, voices, pan, send taps), stage B (aux returns, master), the
  job-share tables for the Processing Load window and the simulated load
  for the bench. Carve the self-contained parts into their own types with
  one job each and a small interface, so the renderer is left to order the
  stages: candidates are the job table + voice bucketing (`buildJobTable`,
  `bucketVoices`, `jobOrder`/`channelToJob`/`voiceOrder`), the job-share
  publishing (`JobShareTable`, `readTrackJobShares`, the two-table sequence
  dance), the per-slot scratch (`panOutput`, `voiceOutput`, `sendScratch`
  sized in `prepareToPlay`), and the stage A and stage B passes as stateless
  functions over a `BlockContext`. Behaviour-preserving: the
  `[parallel]`, `[inserts]`, `[sends]` and `[playback][bench]` scenarios
  stay as they are and must pass bit-identically for every worker count.
  Sequence it with the mono-fold item above and phase 4 (PDC, built on
  feature/effects-pdc), which both touch the same passes: one of the three
  first, the others on top, not interleaved.

- [ ] **Effect editor windows: restore size and z-order too.** A slot's
  "editor" block saves the window's top left corner and whether it is open
  (PR #273), and `MixerComponent::openEditorsLeftOpen` reopens the windows
  there. Not saved: the size of a resized editor, and the stacking order -
  the windows come back in track, aux, master order.

## Export

- [ ] **Track export: one file per track.** Today an export is the main
  mix, the multi-mono variant (`ExportAudioConfig::multiMono`: one mono
  file per bus channel, dry) or one region (`export --region`, dry). What
  is missing is the per-track bounce: every track, or the selected ones,
  as its own file in the track's width, named after the track, over the
  export range. To decide: what a track file contains - the track as it
  sounds in the mix (inserts, gain, pan, with or without its share of the
  aux returns and the master chain) or the dry track - and whether mute
  and solo apply. Surfaces: the export dialog, CLI `export --tracks`, the
  MCP `export_audio` tool, the manual.

## Plugin hosting — follow-ups (found 2026-11-14 in phase 7a)

- [ ] **Offer the JUCE out-of-process patch upstream.** The JUCE submodule
  points at `kvoltmer/JUCE`, branch `audionaut/au-out-of-process`:
  `AudioUnitPluginFormat::setProcessIsolation` loads AUv2 plugins without the
  sandbox-safe flag into Apple's hosting service when the host is sandboxed
  (what Logic does; the OS refuses them in-process with -3000). A pull request
  to juce-framework/JUCE lets the submodule return to upstream once merged.
- [ ] **Say how many Audio Units macOS will ask about before plugins are
  turned on.** "Plugins enabled" in Manage Plugins also allows the Audio
  Units macOS wants lowered security settings for, and the message box only
  says that this may happen. The sandbox-safe flag and the component's name
  are readable without loading (`AudioComponentGetDescription`), so the
  message could name the number, or be left out where there are none.
- [ ] **Try the Audio Unit listing without a scan with real plugins.** The
  list comes from the system's registry (`AudioUnitRegistry`), not scanned
  entries are offered as inserts and first loaded when used, and the
  plugins macOS asks about load one at a time (a declined question answers
  for those waiting). Not exercised by hand yet: the prompt on a first
  insert, a project with several such inserts, and the check of a
  not-scanned plugin that runs inside the app in the scan worker before
  its first load (the slot waits as "loading" meanwhile, no progress bar;
  a plugin that crashes there is skipped).
- [ ] **Time the Audio Unit listing at startup on a machine with many
  plugins.** `syncWithInstalled()` runs on the message thread before the
  window is up and looks each component up by its codes; 10 ms for 23
  Audio Units in a test run. If it shows, describe the components while
  walking the registry once, or sync after the window is there.
- [ ] **Windows/Linux: nothing is listed until Scan is clicked.** Plugins
  are on by default and no scan runs by itself; consider a hint in the
  insert menu, or a first scan when the Manage Plugins window opens empty.
- [ ] **Measure the out-of-process render cost.** Every block of a plugin in
  the hosting service is a cross-process call; small buffers with many such
  plugins may cost noticeably more than in-process hosting. Bench a chain of
  Mikron Delays at 64 and 512 samples against AUDelay in-process before any
  tuning (a larger block for those slots, say).
- [ ] **Editor window of a loading slot.** A window opened while the plugin
  is still on its way shows "Loading the plugin..." and takes the editor when
  it comes, but stays non-resizable (the panel's flag is set at creation):
  let `FloatingPanel` switch resizability on, or reopen the window on arrival.
- [ ] **Export Audio while a plugin is still loading.** The CLI and MCP
  verbs wait for pending loads before they render
  (`ProjectSession::settlePlugins`); the Export Audio dialog
  (`ExportUtil::exportAudio`) and the stem separation dialog do not, so a
  bounce started right after opening a project can render without a plugin
  that is on its way (a loading slot passes its audio through). To decide:
  wait with a progress note, or refuse with a message until the slots are
  loaded.
- [ ] **Plugin state blobs in every undo snapshot.** A structural edit's
  container snapshot carries every hosted insert's base64 state; effect
  plugins are a few KB, samplers can be megabytes. Measure with a heavy
  plugin; if it hurts, intern blobs by hash in a per-engine store and keep a
  reference in the snapshots.

## Memory — follow-ups (found 2026-10-19 in PR #207)

- [ ] **Each undo step keeps two container snapshots.** An
  `UndoableContainerAction` stores the whole `AudioTrackContainer` twice
  as binary streams, `oldMemoryBlock` before the edit and `newMemoryBlock`
  after it, so the undo history grows with project size times steps:
  about 100 KB per split, measured in the live app while cutting one
  clip into 129. Clip-only edits
  already use the smaller `UndoablePlayListItemAction`. Options: store the
  new state as a diff against the old one, or move more edit kinds onto
  per-item actions. `getSizeInUnits` already counts both snapshots, so the
  UndoManager's trimming budget sees the real cost meanwhile.
- [ ] **Every edit still re-initialises every clip, about 20 ms per clip.**
  `PlayListItem::readFromJson` always calls `deinit()` and then `init()`,
  also on the non-rebuild read that applies an edit to the live
  container. So an agent verb applied to the open document retires and
  rebuilds the playback chain of every clip on the track, not only the
  ones it changed: measured in PR #205, the verb time grows by about
  20 ms per clip (1.65 s at 2 clips, 2.56 s at 40). The deinit is there
  because undo replays JSON into reused item objects whose region may
  change. Fix: on a non-rebuild read, keep the chain when region,
  resources and speed are unchanged and only refresh the cheap state
  (position, gain, fades).

## Analysis — follow-ups (found 2026-10-21 in the Essentia removal)

- [ ] **Show Analysis shows nothing for a type that is off in Settings.**
  The auto-analysis defaults (Settings > Analysis) are Segments and Beats;
  Onsets is off. Ticking *Onsets* in a track's Show Analysis menu only
  toggles the overlay's visibility (`toggleAnalysisVisibility` in
  `ChannelGroupHeaderComponent`), and with nothing in the cache for that
  type the overlay stays empty, without a word. Asking to see an analysis
  is asking for it: the toggle should enqueue the type for the track's
  files when the cache lacks it (`AnalysisWorker::enqueue` with an explicit
  type list runs even while auto-analysis is off) and show the clip
  header's progress meanwhile. Worth a hint that the type is off by
  default and where to turn it on, so the next file gets it without the
  detour.
- [ ] **The Auto Edit merge is chaotic on long material.** The hidden
  `[merge-jitter]` scenario (`MergeSensitivityTests`) moves Essentia's own
  recorded boundaries by 0.1 s and re-merges: on the 173 s recording that
  keeps only about half of the cuts, 0.25 s keeps a third, while the 15 s
  and 60 s recordings keep nearly all. Two inherited quirks of
  `EventMerger` do it: the top-N peak ranking of the summed activation,
  and the minimum-length pass that measures each gap against the previous
  peak rather than the last one kept, so a run of close peaks collapses to
  whichever follows a large enough gap. Neither is behind a flag yet, unlike
  the quirks `EventMerger::Parameters` already names; changing them changes
  every user's cuts, so it wants a listening session on the demo material,
  not only the harness.
