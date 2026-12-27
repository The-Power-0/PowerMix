## v0.12.0 — Competitive Mode (alpha)

- Auto CS2 (default), Always and Off resource policies; suspend display-only meter work while competitive mixing is backgrounded, and while minimized in any mode. Idle or quiet UI timer drops from 10 to 2 scheduled ticks/s; foreground restores full meters.
- Preserve fast setup, calibration and startup; monotonic process/companion/settings schedules remain independent of UI cadence. Single-meter paint path avoids unrelated GDI work, and flat EQ reset/disabled ducking avoid redundant computation.
- Shared CS2 executable detection and optional configurable CS2 mixer auto-profile. No game injection, hooks, affinity or priority changes.
- Live engine health: capture/render frame progression, cadence, device periods, lock misses, discontinuities and recovery counts. Session reports capture UI and meter suspension counts. These are software indicators, not end-to-end latency or FPS measurements.
- Preserve Connection Intelligence, audio buffers, virtual endpoints and DSP; physical load testing pending.

## v0.11.0 — Connection Intelligence (alpha)

- Isolate LAN transport failures from the desktop mixer; recreate failed sockets with bounded 250 ms–4 s retry backoff. Preserve the locked room peer IP and fresh session nonces; no automatic peer substitution.
- Live arrival jitter, playout queue, confirmed sequence gaps, connection counters, and Advanced → Connection diagnostics. Echo existing hello header sequences for application round-trip estimates; older peer builds remain compatible but do not report RTT.
- Conservative sustained-jitter floor within the existing 2–4 packet target, with slow relaxation after quiet conditions; stable path unchanged. No change to PCM packets, buffers, or physical periods.
- Bounded desktop audio device reopen on recognized device invalidation/service/stall errors, at 1/2/4 s delays. Same endpoints and previously selected peer; stop cancels retries. Whole-route reopen can interrupt audio.
- Tests cover backoff, peer lock, sequence echo and nonce isolation, jitter protection and failure classification. Actual dual-PC fault/reconnect tests remain pending.

## v0.10.0 — Advanced Mixing (alpha)

- Dedicated smoothed game/chat balance that preserves independent per-channel and master levels. Center restores normal mixing.
- Optional 25/40/60% voice ducking, using only audible received peer voice, with causal attack, hold and release. No lookahead or extra audio frames.
- Persistent listening trim per room or manual private IP, applied to the existing single remote peer. No change to wire protocol or two-PC architecture.
- Save mixer profiles for CS2 or other executable basenames; opt-in automatic switching restores the non-game mix when games close. Profiles store gain, balance and ducking, not microphone or EQ settings.
- Opt-in Windows global shortcuts (Ctrl+Alt+F6 through F11), with all-or-none registration. Saved settings are local; no game memory, injection or hooks.
- Existing Audio Studio, playback recovery, virtual routing and microphone settings preserved. Automated tests cover neutral equivalence, ducking, peer gain and profile persistence/selection. Physical Windows validation pending.

## v0.9.0 — Audio Studio (alpha)

- Independent three-band causal peaking EQ (120 Hz, 1 kHz, 4 kHz; ±6 dB in 3 dB steps) for game, remote voice and microphone, with flat default and smooth live curve transitions.
- Studio menu: Original, Competitive FPS, Voice Clarity and Cinematic profiles; independent per-band adjustments, persistent settings and optional game/chat peak protection. Existing microphone raw bypass still overrides its EQ.
- Preserve 0.8.1 playback recovery, gate/calibration, local sidetone, live meters, route sizes and LAN protocol. No new audio buffers; enabled EQ has frequency-dependent phase response.
- Automated DSP tests; physical Windows audio and latency validation pending.

## v0.8.1 — Playback Clock Stability (alpha)

- Detect sustained exclusive headphone submission deficits even when the device advertises 48 kHz and the stream opens successfully. Sample hardware IAudioClock separately.
- Preserve the 5 ms baseline; recover only an unhealthy headphone stream using a 6 ms exclusive timer fill target or bounded 6/8/10 ms event profiles. Keep the LAN session, physical capture, virtual microphone and existing FIFO allocations intact.
- Nonblocking game/sidetone reads on the headphone worker, fast PCM16 encoding, responsive bounded drift correction; retain per-attempt and cumulative telemetry.
- Fallback may briefly interrupt playback and add endpoint-specific latency. Tests model the Lenovo's 38,885 frames/s report; physical validation pending.

## v0.8.0 — Voice Fidelity (alpha)

- Shared capture-only adaptive soft gate with hysteresis, hold and release; adjustable mic gain/threshold, optional tone and raw bypass. No extra main-path audio buffering.
- Two-phase noise/speech calibration, local preferences, input meter and optional local-only monitor.
- Slew-limited LAN drift controller and short fades after packet concealment or trims; preserve 48 kHz, 3 ms PCM and route buffer sizes.
- Capture clipping and LAN continuity diagnostics. Physical validation remains pending.

## v0.7.1 — Virtual audio endpoint naming repair (alpha)

- Advertise branded USB product and per-direction physical terminal strings in the user-mode companion; retain existing USB VID/PID, serials, topology, timing, transport and signed driver.
- Replace the unsupported direct endpoint property-store write with an optional Windows endpoint-description policy call, read back actual names, and log failures from the elevated helper.
- Accept both old and branded adapter identities, reject ambiguous routes, and preserve existing endpoint IDs. Windows may retain cached labels or append the adapter name; physical validation required.

## v0.7.0 — Managed virtual audio (alpha)

- PowerMix automatically starts two virtual cables in a windowless companion, with a dedicated Start/Stop virtual audio control. Stopping mixing leaves the devices available; exiting PowerMix closes its private lifetime pipe, even if the app crashes. One bounded recovery attempt follows an unexpected exit; an already running external companion is not taken over.
- The existing elevated USB/IP attach broker attempts to rename the four endpoint friendly names to PowerMix Headphones, PowerMix Microphone, PowerMix Internal Mic Feed and PowerMix Internal Game Capture in the default Program Files installation. UAC is still required. Windows may reject endpoint property changes; the original names remain usable. Custom/portable installs skip elevated branding. No driver or Windows default-device settings are modified by the branding step.
- Select PowerMix Headphones and PowerMix Microphone in CS2 if the names are verified; otherwise select Speakers (Virtual Cable 01) and Microphone (Virtual Cable 02). Never select the internal feed. Route identity uses adapter name and direction instead of the editable friendly name, and rejects ambiguous pairs. The existing 20 ms companion buffer, audio engine and LAN discovery are unchanged.
- Hardware validation pending: Windows endpoint name readback, startup/UAC, cleanup, crash recovery and two-PC gameplay.

## 0.5.6 — PowerMix branding
- Approved vector logo and emblem; branded desktop header, Windows executable and installer icons.
- No changes to audio processing, endpoint routing, LAN voice or driver dependency handling. Windows visual and hardware validation pending.

## 0.5.5 — Native desktop refresh
- New dark device setup and mixer panels, automatic unique virtual-route mapping, unified Start/Stop, live game/chat/output/microphone peaks, and report folder access.
- Preserve 0.5.4 timing, exclusive routing, consent and dependency behavior; peak telemetry uses relaxed atomic block maxima. Save report on exit of an active successful session. Windows visual and in-game validation pending.

## 0.5.4 — Virtual transport timing and continuous source
- Patch pinned USB/IP companion to keep isochronous deadline phase across ordinary host jitter and order requests within each endpoint, with bounded re-anchor after a stall. No upstream kernel driver modification.
- Add shared-mode digital-zero game endpoint keepalive while routing; no GUI setting, no game input modification, exclusive headset periods and LAN voice unchanged. Report keepalive frame progression. Hardware validation pending.

## 0.5.3 — Game transient and silence handling
- Game-only sparse-source playout: bounded short-burst deadline, drain received samples, reset adaptive target on idle, classify short active gaps on packet return instead of treating silence as starvation. No repeated tail or game fade-in; preserve continuous drift correction. No change to physical audio or LAN voice paths.
- Add tests for isolated 10 ms stereo transients including quiet tails, repeated short bursts, active starvation and continuous ±1000 ppm drift. Add source packet-gap, silence and position diagnostics. Hardware validation pending; upstream lost frames cannot be reconstructed.

## 0.5.2 — Audio continuity hotfix
- Split the physical capture/render, virtual loopback and virtual mic feed into independent MMCSS workers; retain isolated LAN network worker and microphone-only transmit.
- Use bounded packet-aware adaptive buffering and fractional rate correction, without trimming to two render periods or clearing good audio on discontinuity flags. Feed uses padding-aware shared rendering; physical I/O retains exclusive periods.
- Add synthetic burst, drift, re-prime and capacity tests; report endpoint elapsed time, effective rates, maximum packet/event gap, queue occupancy, underrun and startup silence. Hardware validation pending.

## 0.5.1 — Private-signing release candidate
- Retire experimental first-party kernel driver; keep existing USB/IP installer / Virtual Cables path.
- Require timestamped shared The-Power-0 private Authenticode signatures on PowerMix CLI, GUI and setup before publishing this prerelease. The companion and uninstaller remain unsigned by our certificate. No audio engine changes or new live validation.

## 0.5.0 — Native desktop setup alpha
- Installer with pinned USB/IP download, SHA-256 and Authenticode fail-closed gate, healthy signed dependency detection and explicit repair, restart handling, bundled companion and dependency preparation GUI.
- Production signatures for PowerMix itself and end-to-end Windows validation remain out of scope of this alpha.

## 0.4.0 — Integrated MixAmp alpha
- Preserve Skydive experimental branches; add combined game/LAN voice and microphone route, independent smoothed levels, desktop controls and audited release gates.
- No Windows runtime qualification or automatic dependency installation yet.

# Changelog

## 0.3.0 — Virtual audio driver foundation

- Pinned SysVAD derivative with separate bounded game and mic routes plus an internal injection endpoint.
- New local routing lab; unchanged LAN voice engine.
- Separate WDK build and unsigned development package. Driver load, CS2, integrated mixing and production signing remain unvalidated/planned.

## 0.2.2 — Persistent voice and reconnect

- Opt-in local profiles keyed by endpoint IDs; persistent duration and explicit TALK on every launch.
- Reconnect to selected IP with fresh nonces, epoch-tagged blocks and silence while disconnected.
- Preserve 0.2.1 timing, physical exclusive backend, and planned first-party virtual endpoints.

## 0.2.1 — Voice reliability

- Preserve successful hardware periods and wire protocol; prime queues using actual render buffer size.
- Distinguish a transient empty tail from an evidenced sequence gap, re-prime on sustained starvation, and adapt queue target.
- Add fractional occupancy-based rate correction, stale packet rejection and independent network sequence telemetry.
- No new hardware validation, virtual driver, or CS2 mixing.

## 0.2.0 — Early live LAN voice

- Add opt-in peer discovery/address selection and bidirectional 48 kHz mono PCM16 UDP transport on private Ethernet IPs; dedicated audio/network threads and nonce-matched sessions. Trusted LAN only, unencrypted and unauthenticated.
- Use supported WASAPI exclusive physical capture/playback, default 3/5 ms requests, explicit stable profile and 10 ms playback-open fallback.
- Bounded queues, reordering, concealment, adaptive priming, occupancy trimming, microphone mute, remote gain and local session telemetry.
- Preserve the final requirement for PowerMix-owned virtual render and capture endpoints, integrated game/voice mixing and exclusive physical backend with planned shared fallback. No virtual driver, native live cyclic DMA or CS2 integration yet.

## 0.1.13 — Final audio validation

- Focus Option 12 on 30-second idle and 45-second bounded synthetic CPU pressure trials for mixed watchdog, precision, and supported exclusive WASAPI duplex.
- Report the smallest shared passing read-only queue target across idle/load, including 7/10/12 ms control targets; preserve functional and strict grades.
- Add optional isolated local acoustic chirp calibration (submission to microphone timestamp), five quiet markers, ambiguity and discontinuity checks; no mic PCM saved or played.
- No new voice transport/networking, live cyclic DMA writes, or game-audio routing.

## 0.1.12 — Precision playback and mixed audio lab

- Compare watchdog, precision timer with bounded spin tail, and short full spin affinity render; measure actual interval and query distributions.
- Split current query age from observed service intervals; add queue targets 4, 6, and 8 ms and count modeled reserved-boundary misses separately from guarded queue gaps.
- Add exclusive event WASAPI capture + native cyclic render, actual concurrent RUN overlap, longer watchdog stability grade and separately labeled functional/strict results.
- Retain native capture sweep, larger capture control and fault isolation; all tests are silent/read-only shadow planning.

## 0.1.11 — Cyclic lead and mixed duplex lab

- Prioritize the verified PCM16 traditional cyclic playback path; compare baseline and paired position-query RUN.
- Add read-only paired play/write cursor summaries and guarded shadow queue planning for 1, 2, 3 and 5 ms, including blocked windows and gaps. No live DMA writes.
- Pair strictly verified notification capture with traditional cyclic playback; retry alternate capture policy or a larger verified size and separately grade longer hybrid reliability.
- Retain worker isolation, safe cleanup, discovery-only grading, silent playback and WASAPI fallback.
- Test ring wrap, equal/unaligned positions, delayed observations, shadow gaps and mixed-stage mapping.

## 0.1.10 — Playback architecture lab

- Compare aligned 256/480-frame notification allocations in two PCM formats; report exact requested and actual bytes, and accepted pin format.
- Add traditional non-notification cyclic render controls using the documented allocation property, silence-only prefill and full cursor-based grading; do not promote controls to notification/duplex success.
- Descend through aligned notification requests when a baseline succeeds, retaining format and retrying with the alternate profile.
- Capture render exit KS state and driver play/write offsets; preserve the verified capture sweep and worker safety constraints.
- Add unit coverage for plain ring validation and all architecture stage/duplex mappings.

## 0.1.9 — Playback recovery and adaptive verification

- Poll render packet count independently of notifications; record startup submissions, notification starvation and independent progress stalls.
- Compare hybrid timer/spin, event watchdog and bounded spin-affinity profiles, with limited retries and distinct allowed logical processors for affinity duplex.
- Add discovery-only capture grading for bounded missing observations without inferring unseen wraps or certifying continuous streams. Report separately from verified sizes.
- Keep sequential silence submissions, validated read-only register access, metadata-only capture, cleanup checks, worker isolation, and WASAPI fallback after ordinary failures.
- Unit tests cover segment-only grading, sparse/stalled rejection, packet polling cadence and stage/profile routing.

## 0.1.8 — Mapped WaveRT position register lab

- Validate and read the per-pin, driver-mapped hardware position register, with guarded read-only access, bounded offset/width/alignment/accuracy checks, and IOCTL fallback before RUN.
- Short diagnostics use bounded high-frequency polling to avoid timer-induced cursor observation gaps; report CPU usage and the true verification source. Retain strict missed-wrap rejection.
- Test render first without the repeated stopped allocation survey. Add one bounded resource-busy pin reopen/retry; never restart services or disable devices.
- Keep isolated workers, silence-only playback, no captured sample access, progressive smaller sizes and WASAPI fallback.
- Add register range/overlap/accuracy and poll interval unit tests.

## 0.1.7 — Legacy WaveRT compatibility

- Independently verify bounded modulo byte cursor progression with high-resolution polling between DMA notifications when newer packet properties are unsupported.
- Report wrap ambiguity, implausible offsets, query timing, progression source and observed notification ratio.
- Prime packet zero in PAUSE; submit subsequent silent packets after RUN using sequential packet-count or validated cursor scheduling. Fail closed on unverified or missed packet deadlines.
- Preserve isolated staged capture/render/duplex trials, silence-only rendering, and metadata-only capture.
- Add deterministic cursor-wrap, delayed observation, invalid delta, stalled cursor, sub-ms and playback sequence tests.

## 0.1.6 — Direct WaveRT streaming lab

- Resolve ambiguous playback host/offload pins via the driver audio engine descriptor.
- Isolated active KS notification-buffer capture packet metadata and silent playback tests; explicit state transitions and cleanup.
- Conservative 5 to 0.5 ms request sweep with independent packet/presentation progression, DMA timing and duplex verification; high-MMCSS WASAPI diagnostic fallback.
- Progress journal, no raw position register read or microphone PCM storage/monitoring. Option 12 requires explicit RUN.

## 0.1.5 — Scheduling recovery

- Run event-driven scheduling first in isolated child jobs; disable crashing shared device clock survey by default.
- Preserve stage progress and native exit codes even when a worker exits unexpectedly; automated child-process isolation test.
- Reopen opaque MMDevice adapter IDs via IKsControl and compare exact physical-link identities to KS graph; ambiguous matches still fail closed.

## 0.1.4 — Native Audio Lab

- Resolve selected endpoints through SetupAPI interface aliases, connector pin IDs, KS topology and physical connection traversal; reject ambiguous or unavailable pins.
- Fine stopped-pin WaveRT buffer sweep from 0.5 to 10 ms, including notification-buffer allocation and hardware latency/register metadata.
- Option 11: shared-mode IAudioClock2 device-position survey and paired dedicated-worker exclusive MMCSS high, logical CPU affinity, and hybrid event/clock-polling profiles.
- Report position step sizes, timing, progress and scheduling metrics. No direct KS RUN, audio sample access, permanent settings, or additional driver.

## 0.1.3 — Low-Level Audio Lab

- Timer-driven exclusive WASAPI with target-padding partial writes and one-shot waitable timers.
- Dedicated capture/render workers and sustained clock, frame and padding measurements.
- KS audio filter inventory; opt-in, exact-match-only stopped-pin WaveRT allocation and register metadata.
- New options 9 and 10; no extra hardware, new drivers, mapped-buffer streaming or VB-Cable required.

## 0.1.2 — Exclusive Tuning Lab

- Fine 0.25 ms exclusive-period sweep; alternate PCM layouts and silent flag versus zero PCM.
- Per-endpoint stall detection, actual transferred-frame progress and audio clock verification.
- Bounded automatic full-duplex candidate selection, longer verification and opt-in synthetic CPU workers.
- New option 8 and --tune CLI; no third-party virtual audio cable required.

## 0.1.1 — Advanced Latency Lab

- Real exclusive-mode initialization, aligned-buffer retry and native PCM/float format matrix at 44.1/48/96 kHz.
- Simultaneous microphone and headphone stability checks across shared, raw, hybrid and exclusive-duplex configurations.
- Experimental existing VB-Cable game routing to exclusive physical output, optional shared microphone fallback, bounded stereo queue and conservative gain default.
- Callback, capture packet age, queue, and stream diagnostics. No acoustic latency or CS2 frame-time measurement is claimed.
- Original device scan, LAN diagnostic and correlation retained. No custom drivers, voice transport, permanent routing changes or microphone monitoring.

## 0.1.0 — Latency Lab

- Native C++20 Windows console diagnostic with an interactive menu and CLI.
- WASAPI IAudioClient3 endpoint discovery, period and format queries, explicit standard/raw default/minimum shared stream benchmarks.
- LAN UDP round-trip loss and jitter diagnostics, short-lived private-interface listener.
- Offline stereo PCM16 WAV relative-arrival correlation, confidence and ambiguity checks.
- Local JSON reports; no audio persistence, monitoring, virtual devices or automatic Windows setting changes.
- Portable logic tests and Windows x64 build workflow.

Not a voice client yet; hardware and acoustic latency require machine testing.

