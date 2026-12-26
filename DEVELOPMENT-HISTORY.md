# PowerMix development history — archived documentation

> Historical snapshot of the desktop release branch documentation through 0.7.0. See [PowerMix](README.md) for current setup, and [CHANGELOG.md](CHANGELOG.md) for ongoing changes. Older milestone instructions may no longer apply.

---

# PowerMix

<p align="center"><img src="assets/PowerMix-logo.svg" alt="PowerMix" width="520"></p>

**Native Windows audio control and ultra-low-latency LAN voice — without additional hardware.**

## v0.7.0 — Managed virtual audio (alpha)

- PowerMix automatically starts two virtual cables in a windowless companion, with a dedicated Start/Stop virtual audio control. Stopping mixing leaves the devices available; exiting PowerMix closes its private lifetime pipe, even if the app crashes. One bounded recovery attempt follows an unexpected exit; an already running external companion is not taken over.
- The existing elevated USB/IP attach broker attempts to rename the four endpoint friendly names to PowerMix Headphones, PowerMix Microphone, PowerMix Internal Mic Feed and PowerMix Internal Game Capture in the default Program Files installation. UAC is still required. Windows may reject endpoint property changes; the original names remain usable. Custom/portable installs skip elevated branding. No driver or Windows default-device settings are modified by the branding step.
- Select PowerMix Headphones and PowerMix Microphone in CS2 if the names are verified; otherwise select Speakers (Virtual Cable 01) and Microphone (Virtual Cable 02). Never select the internal feed. Route identity uses adapter name and direction instead of the editable friendly name, and rejects ambiguous pairs. The existing 20 ms companion buffer, audio engine and LAN discovery are unchanged.
- Hardware validation pending: Windows endpoint name readback, startup/UAC, cleanup, crash recovery and two-PC gameplay.

## v0.6.0 — Automatic LAN rooms (alpha)

- Turn on LAN voice, choose **Auto room**, and press **Start mixing** on both PCs. The default room is HOME, so no IP entry is required. **New code** generates a random room identifier; enter the same code on the second PC to create a separate room. LAN voice still requires explicit confirmation on each PC.
- Room discovery uses low-rate IPv4 UDP control broadcasts on port 47472. It selects an active private Ethernet/Wi-Fi adapter (preferring a gateway and wired Ethernet), validates same-subnet offers, expires stale entries, and requires mutual selection before opening the existing direct voice connection on UDP 47471. Multiple eligible peers are flagged rather than arbitrarily chosen. A session pins one peer IP; reconnecting from that same IP is supported. If the IP changes or a different peer is needed, stop and start a new room session.
- Local game/microphone mixing stays active while searching. If discovery cannot initialize, local mixing remains available; stop and switch to **Manual IP** for the previous connection workflow. Windows Private firewall access is needed for discovery and voice. No server, internet, router forwarding, or third-party voice relay.
- Rooms are two-PC only; room identifiers are visible in LAN discovery and are not passwords or encryption. Use only on trusted private networks. No room directory or group chat is included. Existing game FIFO, physical WASAPI periods, mic/gain processing, voice packet format and Virtual Cables companion are unchanged. Both PCs should run the same release; real two-PC hardware testing remains pending.

## v0.5.6 — PowerMix branding (alpha)

- Approved red-and-silver PowerMix vector identity, native desktop header emblem, multi-resolution Windows executable and installer icons.
- Branding-only patch; the audio engine, LAN protocol, virtual cable mapping and signed USB/IP dependency handling are unchanged. Windows appearance and in-game validation remain pending.

## v0.5.5 — Streamlined desktop (alpha)

- Native dark desktop with separate Devices and Mixer panels, four live signal meters, a single Start/Stop action and visible session/peer status. No additional UI framework or runtime.
- Select only the physical microphone and headphones. PowerMix automatically maps the three uniquely named virtual endpoints; missing or duplicate endpoints prevent starting. Prepare virtual audio is unavailable when the required endpoints are already present.
- Reports opens the local diagnostic folder; stopping or closing an active session saves the last successful report. LAN remains explicitly opt-in and requires confirmation. The 0.5.4 transport changes are retained; Windows and in-game validation are pending.

## v0.5.4 — Virtual transport timing (alpha)

- Patch the pinned open-source Virtual Cables companion's USB/IP isochronous scheduler. Preserve endpoint clock phase across minor late host submits, only re-anchor after >30 ms lateness, and preserve request order independently per endpoint. This is a user-mode companion change, not a kernel driver change. Includes deterministic 10,000-request clock regression and endpoint order test.
- Maintain an active shared, digital-silence render stream on the game cable while running; existing WASAPI loopback captures the Windows mix. No A/B switch or additional setup. Report game keepalive frame counts and timing. The physical exclusive capture/render and LAN voice paths are unchanged. Real hardware playback still requires validation.

## v0.5.3 — Transient and silence-aware game playback (alpha)

- Game-only sparse capture policy: short bursts drain even below the queue target after a bounded deadline; distinguish idle/long packet gaps from short active gaps and reset target after idle. Preserve original stereo transient samples in short drains; no repeated synthetic tail or fade-in on game audio. Initial game buffering target remains 25 ms; no claim of measured acoustic latency. Added capture-position and silent-packet diagnostics. Physical audio, LAN voice, mic-feed policy and signed USB/IP dependency are unchanged. Actual Windows sound quality and virtual source stability still need testing.

## v0.5.2 — Audio-continuity hotfix (alpha)

- Independent audio workers for each endpoint; physical mic/headphones retain exclusive 3/5 ms requested periods, virtual mic feed uses shared padding-aware render. Preserve packet bursts, bounded adaptive re-prime and limited rate correction; no more queue trimming to two output periods. Game FIFO initial target 25 ms (1200 frames), mic FIFO initial target 10 ms (480 frames); actual queue occupancy varies and is reported. No acoustic latency claim. The new synthetic packet/drift tests do not prove real hardware performance.

- Native GUI with independent game/chat/master/mic gain, microphone mute, local-only and explicit LAN voice, device selection/refresh, and a **Prepare virtual audio** action that launches the pinned companion with two loopback cables. Accept the companion's Windows UAC prompt; the app waits for endpoints. Closing PowerMix requests its own companion to close; an independently started companion is untouched.
- Windows x64 installer downloads USB/IP 0.9.8.1 from the fixed upstream GitHub release only if missing, verifies pinned SHA-256 and Windows Authenticode validity, blocks abnormal kernel code-integrity mode, then launches the vendor installer. No unsigned PowerMix kernel driver or security bypass. A failed download or verification stops setup. A reboot is requested after installing the dependency. Setup skips the download when the installed executable and a present, healthy, signed USB/IP virtual host controller are both detected. Broken or incomplete installations require explicit repair approval; an indeterminate PnP query blocks automatic setup. Compatibility still requires endpoint testing. Uninstall PowerMix separately from USB/IP (which may be shared with other applications).
- **Virtual audio dependency:** Virtual Cables (BSD-2-Clause; pinned sources and notices) uses USB/IP and built-in Windows USB Audio. The custom WaveRT kernel driver has been retired; its source remains in Git history. The published 0.5.0 alpha is unsigned; 0.5.4 publication requires verified private Authenticode signatures. See [private signing](docs/PRIVATE-SIGNING.md).
- In the GUI, use **Prepare virtual audio**, wait for the unique virtual endpoints, select physical devices, then press Start mixing. The uniquely named 01 game/02 microphone endpoints are mapped automatically. Set CS2 output to Speakers (Virtual Cable 01) and input to Microphone (Virtual Cable 02). Never use the internal mic feed as a default playback device. For trusted LAN voice, use Auto room with the same room code on both PCs, or select Manual IP and enter each PC's local and other PC's peer IPv4; approve the explicit session. GUI saves a local diagnostic report on normal stop.
- Put both PCs on the same version. No claims of exact acoustic latency or stable in-game performance yet. Read the [test checklist](docs/ALPHA-VALIDATION.md) before using in competitive matches.

## v0.4.0 — Integrated MixAmp alpha
The native desktop now combines local virtual routes and optional persistent trusted-LAN voice in one physical duplex audio path. Game stereo and received mono chat are mixed into the exclusive headphones; processed physical microphone goes independently to the virtual capture route and, only when explicitly enabled and peer-connected, to LAN voice. Game, chat, master and mic gain are independent. Stop releases streams. The desktop can run locally without a peer; CS2 routes must be selected manually. No game injection. See [repository audit](docs/REPO-AUDIT.md).

This is a development milestone, not a validated production release. The integrated virtual route, queue timing, virtual device format, actual microphone isolation and CS2 performance must be tested on Windows. The LAN remains plaintext, trusted networks only. The original CLI diagnostics remain available.

## Virtual Cables route (alpha)

Option 15 uses Virtual Cables and USB/IP-Win2. The CI bundle includes a companion built from pinned upstream source; when endpoints are missing, Option 15 can offer to launch it with explicit consent. Setup handles the pinned, independently signed USB/IP installation. The companion's unpinned download is disabled. Runtime lifecycle and routing still require validation.

- Use the original unique endpoint names: send game audio to `Speakers (Virtual Cable 01)` and select `Microphone (Virtual Cable 02)` as the application's microphone. PowerMix routes game loopback to physical headphones and the physical mic to `Speakers (Virtual Cable 02)`.

- This bounded local test is not the combined LAN mixamp. Game loopback is shared; physical devices and mic feed use exclusive streams. Configure application devices separately. Renamed or duplicate endpoints are not auto-selected.

- Basic Windows Sound loopback and isolation were observed for pairs 01 and 02, but PowerMix/CS2 end-to-end behavior, stability, drift, and latency remain unvalidated. The upstream free version reports a memory error and clock drift.

- The exact packaged driver signing and redistribution remain unverified. The inspected USBIP installer had a valid signature; the inspected Virtual Cables installer had no visible signature. Check upstream licenses before redistribution.

## v0.3.0 — Retired first-party driver experiment (historical)

The custom WaveRT kernel driver is no longer built, packaged, or selected. Git history preserves the experiment. Physical-device WaveRT diagnostics remain available independently.

## v0.2.2 — Persistent LAN voice and device profiles (experimental)

- Option 14 can run continuously (duration 0, default for new profiles) or for 10–3600 seconds. Q or Ctrl+C stops and generates the local report. Initial connection waits indefinitely in persistent mode.
- Optional local profile in `%LOCALAPPDATA%/PowerMix/voice.conf` stores physical endpoint IDs, peer/local IPv4, duration, stability and gain. Reuse, edit or forget it on the next launch. Missing devices require reselection. TALK is required every time; no automatic startup.
- Reconnect to the same selected IP after BYE or a three-second liveness timeout, using fresh session nonces. Discard old-session audio by epoch, reset playout/clock correction, suspend microphone PCM transmission and render silence while disconnected. Physical exclusive device streams stay open. A returning peer resumes voice without another prompt during the explicitly authorized session.
- Retains 0.2.1 audio timing and wire framing; update both PCs. New connection/disconnection counters. Trusted LAN only (no encryption/authentication); no virtual devices, game mixing or new physical validation yet.

**Retest:** Run Option 14, save settings, type TALK on both PCs, set duration 0. Stop one peer with Q, restart it with the saved profile and TALK, and confirm clean reconnection. Test mute, stop, and a 10–30 minute session; send reports. No reboot or virtual cable.

## v0.2.1 — Voice reliability (experimental)

0.2.0 passed real two-PC listening tests with effectively imperceptible perceived delay, 3 ms physical capture and 5 ms physical playback. One 120-second report showed zero capture discontinuities, zero queue drops, 0.127 ms arrival jitter EMA, 427 concealments and 422 late packets. The last two counters are not independent packet-loss measurements.

- Preserve the successful 48 kHz mono PCM16, 3 ms UDP wire format, physical WASAPI periods and dedicated threads. Interoperable wire framing with 0.2.0, but update both PCs for the test.
- Prime from the actual render period (normally three 3 ms blocks for 5 ms playback), hold the expected sequence when the receive tail is temporarily empty instead of skipping a potentially late packet, raise target on recurring stalls, and reduce it toward the initial target after sustained clean service.
- Bounded fractional rate correction (±2500 ppm) for independent endpoint clocks; stale TX/RX limits and high-water trimming bound delay. A 64-packet sequence window distinguishes duplicate/reordered/confirmed missing packets from render concealments and tail holds.
- New metrics: tail holds, stale drops, confirmed network gaps, jitter peak and drift correction. These are telemetry, not acoustic latency. Initial queue target may be larger than 0.2.0; no new live physical tests yet.

Retest Option 14 on both PCs in low latency mode for 120 seconds; send both reports and describe sound quality. No reboot or virtual cable.

## v0.2.0 — First LAN voice engine (historical)

**Option 14 — LIVE LAN VOICE:** direct full-duplex speech between two Windows PCs on a trusted private LAN. Select the physical headset microphone and headphones on each PC, enter their respective Ethernet IPv4 addresses (or use the optional 15-second discovery scan, then explicitly select the other PC), choose low latency or stable, and type TALK on both. If Windows prompts for firewall access, allow Private networks only. UDP 47471 is bound to the selected IP; no server, Internet service, router port forwarding or virtual cable. Discovery sends control packets only; the live stream sends **unencrypted** mono PCM to the selected peer after session matching. Nonces distinguish sessions, not authentication. Do not use on untrusted networks.

- Dedicated high-MMCSS capture and playback threads, separate event-driven network thread. Request 3 ms capture, 5 ms exclusive playback (10 ms fallback or stable preset), 48 kHz mono PCM16 with 3 ms blocks.
- Bounded SPSC queues; receive-side reordering, duplicate and late rejection, silence concealment, re-priming, adaptive 6–12 ms nominal receive queue (stable starts at 9 ms), and occupancy-based block trimming to bound long-term drift. No full fractional resampler yet.
- Live counters and local JSON report. M toggles microphone mute, Q or Ctrl+C stops and saves results. No recording or telemetry upload. No physical endpoint changes or driver install.
- **Actual hardware voice latency is not yet validated.** The 0.1.13 report verified mixed native render shadow queues, not live writes. 0.2.0 uses supported WASAPI exclusive audio I/O on separate threads; previous 5 ms render results were functional in selected diagnostics but the single-threaded extended all-WASAPI test failed. This is the first two-PC live test. No write to a native WaveRT DMA buffer.

### Final application requirement — PowerMix-owned virtual endpoints

PowerMix must provide its own Windows audio endpoints, selectable in CS2 and Windows, without VB-Audio or any third-party virtual cable:

- **PowerMix Game / Headphones:** virtual render endpoint for CS2 and other game audio; the engine receives and mixes this PCM with LAN voice, independently adjustable game/chat and master volume, processing and EQ.
- **PowerMix Microphone:** virtual capture endpoint for processed physical microphone audio, selectable in CS2 voice settings. Microphone audio must not include incoming voice/game by default, avoiding echo and feedback.
- Physical EPOS/Realtek devices remain backend endpoints. The intended low-latency mode reserves both physical devices exclusively when supported and routes applications through PowerMix-owned endpoints; an explicit shared-mode fallback is planned for unsupported hardware or coexistence needs.
- The selected architecture uses Virtual Cables, the upstream signed USB/IP transport, and the built-in Windows USB Audio driver instead of a custom kernel driver. The native cyclic backend remains a separate experimental optimization. These features were not shipped in 0.2.0.

First voice test: close CS2, Mumble and other audio apps; use the low-latency preset with both headsets at low volume, test 120 seconds and send both voice JSON reports. If audio cuts out, retry stable. No reboot required.

## v0.1.13 — Final audio validation (historical)

The Lenovo v0.1.12 report showed functional 3 ms exclusive WASAPI capture with native cyclic playback, including a 20 second watchdog trial with no capture discontinuities. The 6 ms shadow target passed with yielding scheduling; a 4 ms target passed in one full-spin trial at nearly one core of CPU. Neither measures acoustic latency.

**Option 12:** initial cyclic control (default 5 s); 30-second idle and 45-second normal-priority synthetic CPU pressure trials for mixed watchdog and precision render, and supported exclusive WASAPI duplex. Pressure uses up to four logical CPU workers, not actual CS2 or GPU load. Report functional/strict outcomes separately and the smallest common passing shadow target across idle and load, without live DMA writes. No repeated sub-ms capture sweep. Runs approximately four minutes. Close audio apps, select Realtek mic/headphones, type RUN. No restart required unless device access fails.

**Option 13 (optional, audible):** remove headphones from ears, place selected boom mic next to earcup, set a low volume, disable Listen to this device, and type CHIRP. Five low-amplitude synthetic measurement chirps are rendered through supported exclusive WASAPI; microphone samples are analyzed in memory and discarded. Match quality, capture timestamps, discontinuities and submission-time uncertainty gate the results. The estimate is software submission to returned microphone sample timestamp, not true mouth-to-ear or LAN latency. May be inconclusive if the signal is too quiet or acoustically distorted. No new device, voice engine, or networking.

## v0.1.12 — Precision playback and mixed audio lab (historical)

Lenovo v0.1.11 measured 19,700 valid paired driver observations across three playback trials with exactly 1 ms play/write separation. All shadow queue targets failed continuous grading, and strict native duplex failed due to capture observation gaps. The 3 ms exclusive WASAPI capture / 5 ms exclusive render fallback was functional, but not strict.

- Compare the existing 1 ms watchdog, a 0.5 ms precision timer with bounded 200 us spin tail (when MMCSS high applies), and a short 0.25 ms mapped spin-affinity control. Report actual poll cadence p50/p95/p99/max, query duration and CPU. The precise spin experiments are diagnostic, not intended for gaming.
- Shadow queues now use current query duration + 0.5 ms as the hypothetical write guard; prior scheduling interval is measured separately. Count modeled boundary misses, rebases and gaps from actual observed virtual cursor advance. Test 1/2/3/4/5/6/8 ms. This does not certify live DMA safety.
- Pair exclusive event WASAPI capture with PCM16 native cyclic render in dedicated threads. Request 3 ms or driver minimum, discard all captured PCM, verify capture clock and actual concurrent RUN overlap. Compare precision/spin profiles and a longer watchdog trial; functional and strict results are distinct.
- Keep native notification capture sweep, larger 10 ms requested capture control when the native pair fails, worker isolation and fallback. No active PCM writes or LAN voice yet.

**Retest:** close other audio apps, launch 0.1.12, select option 12, physical Realtek mic/headphones, default 5 seconds, RUN. No reboot required unless device access fails. This lab may take several minutes. Send the report and progress journal if interrupted.

## v0.1.11 — Cyclic lead and mixed duplex lab (historical)

The Lenovo v0.1.10 report verified the traditional PCM16 cyclic render path: 4,096 actual bytes (21.333 ms ring), nominal cursor progression, no ambiguous gaps, and roughly 1.9% of one logical CPU. The final driver play/write snapshot was 192 bytes apart (1 ms at 48 kHz stereo PCM16). This is only a single snapshot, not a measured playback delay. Notification render did not pass.

Option 12 now focuses on that working interface:

- Repeat the traditional cyclic control, then measure paired driver play/write positions during a separate RUN trial. Independently grade both driver cursors without substituting the mapped cursor; report lead min/median/p95/max, query duration, gaps and errors.
- Simulate 1, 2, 3 and 5 ms queue targets. The shadow planner excludes the reported reserved arc and adds an observation-envelope + 0.5 ms guard. Report eligible/blocked snapshots, modeled queue gaps/rebases and planned bytes. Any invalid/ambiguous trace prevents candidate grading. The guard is a hypothesis, not a certified DMA safety bound. No writes occur during RUN.
- Retain the adaptive notification capture sweep; only strict capture candidates and a verified plain render control qualify for concurrent trials. Render uses a yielding watchdog; capture uses the verified short profile (retry with alternate profile or a larger independently verified capture size).
- After a passing 10-second mixed duplex trial, run a separate 20–30 second hybrid-capture reliability trial. Report its grade separately from short duplex success; compare per-thread CPU usage.
- Preserve isolated workers, fail-closed cleanup, progress journals and WASAPI fallback. Neither captured PCM nor live audio is transported. Allocated ring capacity and cursor separation are not acoustic latency.

**Retest on Lenovo:** restart, close CS2, Mumble and other audio apps, select option 12 and the physical Realtek mic/headphones, accept the default 5 seconds, type RUN. Keep headphone volume low. Send the report JSON and progress JSONL if interrupted.

## v0.1.10 — Playback architecture lab (historical)

The Lenovo v0.1.9 report passed strict 5.333 ms and 2 ms capture rings; active 1.333 ms and 0.667 ms capture were discovery-only because of a few ambiguous observation gaps. All three render scheduling profiles stalled at register position 960 bytes, with allocated size 1,024 bytes, one notification and packet count 1. The requested size was 960 bytes. This suggests an alignment or initialization hypothesis, not a proven cause.

Option 12 now compares independent playback architectures before reusing the v0.1.9 capture sweep:

- Request aligned notification rings of 256 and 480 frames (5.333 and 10 ms at 48 kHz), using both stereo PCM16 and 24-valid-bit PCM in 32-bit containers. Pin creation must accept the requested format, and actual buffer size is validated. Report requested/actual bytes, exact-match flag and format; no assumption that an aligned request guarantees an aligned allocation.
- Test the separate KSPROPERTY_RTAUDIO_BUFFER traditional cyclic mode for both formats with a 480-frame request. It uses the driver's actual allocated ring, which may be much larger than the request. No notification registration or packet submissions in plain mode. Prefill silence only in STOP and observe mapped/IOCTL cursor progression through RUN. Require an unambiguous continuous trace; do not treat missing notifications as a fault in this mode. Plain mode is a control, not a low-latency notification or duplex candidate.
- If a notification baseline passes, try aligned requests down to 192, 96, 64 and 32 frames; retry smaller failed sizes with the alternate bounded spin/hybrid profile. Reuse the successful format for the paired trial. Actual allocation, not the requested duration, is reported for every test.
- Report exit KS state and both AUDIO_POSITION cursors for render to diagnose whether the stream is still RUN and the driver position agrees with the mapped register. Keep independent packet polling and startup submissions for notification mode.
- Preserve the previous capture verification criteria and exploratory-only grade, per-worker isolation, safe cleanup, no live PCM writes, and no microphone samples read.

**Retest:** restart Lenovo, close other audio apps, select option 12 and the physical Realtek endpoints, 5 seconds, RUN. Send the new PowerMix-report-wavert JSON and progress JSONL if interrupted. The additional playback controls can take longer; keep volume low. No production audio transport or acoustic latency measurement yet.

Driver references: [notification allocation](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/portcls/nf-portcls-iminiportwavertstreamnotification-allocatebufferwithnotification), [traditional cyclic allocation](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/ksproperty-rtaudio-buffer).

## v0.1.9 — Playback recovery and adaptive verification lab (historical)

The Lenovo v0.1.8 report confirmed validated mapped position registers on both pins. Capture ran five seconds with 19,880 position observations (99.90% observed byte progression), but one ambiguous gap prevented full verification. Render opened, entered RUN, and accepted packets 1 and 2 after packet zero was primed, but the mapped position then remained stationary and just one notification was observed. No active sub-ms or duplex result was established.

- Compare three isolated playback strategies: timer + short hybrid spin tail, event-driven with a high-resolution watchdog, and bounded mapped-register spin with logical processor affinity. All query the supported packet counter independently of DMA events; write only sequential driver-accepted silent packets. Startup submission diagnostics show current/next indices and errors. A nominal counter cannot override a contradictory mapped register.
- Report progress stalls separately from notification starvation. Sample presentation data less often during service, and record count polls without notifications.
- A questionable capture trace may receive **discovery-only** status if at least 99% of trial time is unambiguously observed, observed segments and notification cadence both track real time, and there are no invalid deltas, service errors or stalls. Ambiguous intervals are excluded, never reconstructed. This grade can guide testing smaller capture buffers but cannot qualify as verified streaming or seed duplex.
- Retry failed normal trials with alternate profiles; report best verified capture/render sizes separately from exploratory capture. Abort all subsequent audio tests after a worker fault, register read fault or failed cleanup.
- Hybrid and watchdog profiles yield between polls; compare their CPU usage against the bounded spin profile. The affinity profile uses allowed logical processors (separate ones for paired streams when available), restored on thread exit. No system or driver settings are changed.

**Option 12 retest:** restart the Lenovo, close other audio apps, select Realtek microphone and headphones, 5 seconds, RUN. Expect more trials than v0.1.8; send the PowerMix-report-wavert JSON (and progress JSONL if a worker fails). Keep volume low. This remains metadata-only capture and silent playback; no actual voice/game routing or measured mouth-to-ear latency.

## v0.1.8 — Mapped position register lab (historical)

In v0.1.7 the Lenovo capture stream produced 1,874 notifications (99.95% of the expected count) and 4,044 byte-cursor samples. Six conservative sampling-gap violations blocked verification, despite 99.54% observed byte progression. All stopped playback pin opens and the active render pin open failed with resource error 1450; no new playback initialization result was obtained. The isolated WASAPI fallback verified a functional 3 ms capture / 5 ms playback pair, not a strict or acoustic latency result.

- Option 12 starts with independent render RUN trials, then capture and simultaneous trials. The repeated stopped allocation sweep is omitted; use option 10 if you specifically need it. Each active worker still discovers the anchored host pin independently.
- Request KSPROPERTY_RTAUDIO_POSITIONREGISTER once on a newly opened pin. Validate width (32 or native 64 bits), alignment, range, non-overlap with PCM, readability, register accuracy and a paused read before activation. The MSVC read is guarded by structured exception handling. Never write the register or read the capture ring; if initial validation fails, use KSPROPERTY_AUDIO_POSITION as in v0.1.7.
- Mapped reads occur at intervals of one-eighth the actual ring duration, capped at 0.25 ms. For trials up to 10 seconds with high MMCSS, a bounded spin-poll experiment avoids timer wakeup jitter and can consume roughly one logical processor per stream; otherwise use the high-resolution timer. Diagnostic only, not intended for use during gaming. Report CPU usage, sample timing, source, wrapping progress and DMA event ratio. Notification timing is observed at the polling cadence in spin mode, not an exact interrupt timestamp.
- A failed active mapped read aborts the trial rather than joining incompatible traces. Keep the previous wrap ambiguity and real-time grading; never infer missing laps or promote a stopped allocation to a verified stream.
- A resource-busy pin-create error triggers one retry after a 750 ms delay on a reopened filter. No global service restarts, driver resets or system setting changes. Worker failure stops further direct RUN trials.

**Retest:** reboot the Lenovo, close other audio apps, choose option 12, physical Realtek microphone/headphones, 5 seconds, RUN. Send the PowerMix-report-wavert JSON. Keep headphone volume low. Driver faults can affect Windows itself even with worker isolation.

Driver interface reference: [WaveRT mapped position register](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/ksproperty-rtaudio-positionregister), [register metadata](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ksmedia/ns-ksmedia-ksrtaudio_hwregister). No new driver, virtual cable or real voice/game routing.

## v0.1.7 — Legacy WaveRT compatibility lab (historical)

On the Lenovo, v0.1.6 resolved both physical host pins, allocated 0.667 ms notification rings in STOP, and ran a 5.333 ms microphone ring for five seconds with 1,872 notifications. The driver did not expose the capture packet/count properties. Playback accepted packet zero in PAUSE but rejected packet one before RUN. No active sub-ms or duplex result was verified.

This version adds a high-resolution one-shot timer to observe the looped play/record byte cursor between DMA notifications. The cursor grade requires a full monotonic, unambiguous modulo trace spanning at least 95% of the trial, real-time byte progression and matching notification cadence. Any long gap, implausible delta or failed query invalidates this fallback; packet/presentation counters are still preferred when available. No hardware register is dereferenced.

Playback now commits only packet zero before RUN. The next packet is submitted immediately after RUN using an available packet count, or a freshly anchored cursor if count is explicitly unsupported. Further packets must be sequential; missed deadlines, ambiguous cursor positions and rejected writes stop the render trial rather than skipping or blindly retrying. The ring still contains only prefilled silence. Reports include cursor wrap counts, ambiguous gaps, maximum query times, measured ratios, progression source and the playback service failure reason.

**Retest:** option 12, physical Realtek microphone and headphones, 5 seconds, RUN. Send the resulting PowerMix-report-wavert JSON. No hardware, virtual cable, live voice or game routing changes.

## v0.1.6 — Direct WaveRT streaming lab (historical details)

The v0.1.5 Lenovo report mapped both adapter topology anchors and confirmed a unique microphone WaveRT pin. Notification allocation rounded a 0.5 ms request to a 0.667 ms two-packet ring; ordinary allocations rounded to 10.667 ms. Playback had two reachable input pins. v0.1.6 queries the KS audio-engine node and its descriptor to select the host pin (not the offload pin) only if the descriptor explains all competing candidates. Otherwise playback remains unavailable.

### Option 12 — active native tests

Close CS2/Mumble, lower headphone volume, plug in the physical headset, launch PowerMix, choose **12**, select microphone and headphones, use **5 seconds** and type **RUN**. Experimental kernel audio driver faults are not necessarily contained by process isolation, even though ordinary worker crashes and timeouts are isolated.

- Read-only graph/descriptor discovery and stopped buffer allocation first.
- Independent capture and render requests of 5, 2, 1 and 0.5 ms at 48 kHz (two-notification cyclic buffer), descending only while each previous request demonstrates functional real-time progression. Actual allocated sizes are reported.
- Each active trial re-resolves device topology, confirms STOP, checks notification support, allocates, registers an event, transitions ACQUIRE/PAUSE/RUN, and stops/unregisters/closes on exit. No raw position register dereference. Render is entirely zero-filled before RUN; no live PCM writes, microphone sample copying, audio monitoring or storage.
- Report DMA event timing, packet count, capture packet metadata/timestamp age where available, and presentation/position data. Packetized playback uses SETWRITEPACKET if accepted; unsupported legacy cyclic playback remains silent. Functional grading requires independently verified progression; strict also checks notification coalescing and MMCSS. Not a measurement of physical acoustic latency.
- Best functional capture/render request pair is tested concurrently, with a conservative retry when appropriate. If no verified duplex pair, an isolated high-MMCSS WASAPI diagnostic is attempted instead; this is not automatic game/voice routing.
- Worker process faults, timeouts, and incremental results are saved to a progress journal. Send **PowerMix-report-wavert-*.json** and, if a worker fails, **PowerMix-wavert-progress-*.jsonl**.

CLI: `PowerMix.exe --wavert MIC_INDEX HEADPHONE_INDEX [SECONDS] --run`. Option 10 stays a stopped-pin probe; option 11 remains the isolated scheduling lab. No new device drivers, virtual cables or live voice transport required.

## v0.1.5 — Scheduling recovery and KS adapter mapping

On the Lenovo, option 11 in v0.1.4 closed the program during the shared-mode device clock survey. The precise native exception is unknown. **Option 11 now skips that probe by default** and runs the five event-driven scheduling profiles first, each in an isolated child process. The parent records worker errors, Windows process exit codes and timeout failures, keeps a flushed JSONL progress journal in the current folder, and produces an aggregate PowerMix-report-schedule JSON report. A failed worker skips subsequent related profiles. Closing the parent kills its child job. An optional CLI-only `--schedule MIC_INDEX HEADPHONE_INDEX SECONDS --experimental-clock` runs the shared hardware clock probes last in separate processes; do not use this for the routine Lenovo retest.

The v0.1.4 KS report showed functioning physical-link/graph inventory but no selected endpoint-to-filter anchors. Adapter topology IDs are opaque MMDevice identifiers, not necessarily KS paths. Option 10 now attempts to reopen the actual adapter via IMMDeviceEnumerator and query its physical links using IKsControl. A unique match of physical target filter/pin identity, source pin, pin count and selected pin direction is required; if still uncertain, allocations are skipped. Raw device IDs and paths are not exported. The probe remains stopped-pin-only.

**Retest:** close other audio apps, choose option 11, select the physical Realtek microphone and headphones, use 20 seconds and YES. Then choose option 10 with ALLOCATE using the same endpoints. Share PowerMix-report-schedule JSON and PowerMix-report-ks JSON; if scheduling is interrupted, also share PowerMix-schedule-progress JSONL. No new driver or physical hardware.

## v0.1.4 — Native Audio Lab (historical)

The Lenovo 0.1.3 test confirmed 3 ms event-driven microphone capture, 5 ms isolated event-driven PCM playback, and functional 6 ms timer-driven playback queueing in duplex. No strict duplex candidate passed. Direct KS allocation was skipped because the endpoint topology path did not exactly match an enumerated filter. This update resolves those paths using documented Windows interface aliases and directional topology/physical connections.

### Test 1 — Option 10: Kernel Streaming topology and WaveRT

Close CS2, Mumble and other audio apps. Plug in the EPOS H3, launch PowerMix, choose **10**, select the physical Realtek Microphone and then Headphones, and enter **ALLOCATE**. Enter alone performs read-only topology discovery.

- Enumerates KS graph connections and physical connections. Resolves endpoint connector identities via SetupAPI aliases and walks signal flow from the capture connector or backwards from the render connector. Report uses filter/pin numbers only, not device paths.
- Only one resolved anchor and one reachable eligible host pin are permitted. A busy, non-looped, unavailable, or ambiguous pin is skipped; friendly names are never used as matching evidence.
- Attempts **0.5, 1, 1.5, 2, 2.5, 3, 4, 5 and 10 ms** allocations using the 48 kHz stereo formats validated on Lenovo (24 valid bits in 32-bit capture and 16-bit render); both plain and two-notification buffer requests use fresh stopped pins. The driver may reject or round requests. No streaming, register dereferencing, audio sample access or driver installation.
- Reports hardware FIFO, chipset/codec delay and position register mapping metadata when exposed. These are reported properties, not acoustic latency. A mapped buffer does not prove that RUN works.

Send **PowerMix-report-ks-*.json**. Command-line equivalent: `PowerMix.exe --ks-scan MIC_INDEX HEADPHONE_INDEX --allocate`.

### Test 2 — Option 11: Scheduling and device clock

Choose **11** and select the same endpoints. Use **20 seconds** per profile, type YES. The test first runs a short shared-mode IAudioClock2 hardware-device-position survey (raw where available), then runs the 3 ms capture / 5 ms playback exclusive event-driven targets (or the device's higher reported minimum) with five profiles: normal Pro Audio MMCSS; high MMCSS; high with distinct allowed logical CPU affinity; high with hybrid clock polling; and high with both affinity and polling. Separate capture/render threads are used throughout. The 1 ms hybrid waits sample the stream clock between events; actual audio I/O remains event-driven. Hardware position is sampled in shared mode only and cannot establish exclusive hardware DMA cadence. Affinity is temporary and uses logical CPUs, not a P-core classification. No real-time process priority or permanent settings are applied.

Send **PowerMix-report-schedule-*.json**. Command-line equivalent: `PowerMix.exe --schedule MIC_INDEX HEADPHONE_INDEX [SECONDS]`.

No live microphone monitoring, PC-to-PC voice, virtual audio cable requirement, game audio routing or physical acoustic latency measurement. Direct KS RUN and mapped-buffer audio transport remain gated on the topology/allocation results.

## v0.1.3 — Low-Level Audio Lab (historical)

0.1.2 found a functional 3 ms capture / 5 ms render candidate, but no strict long-test pair; 5 ms playback was less reliable with explicit zero PCM than with the silent flag. This release investigates alternatives instead of assuming the 8 ms combined nominal periods are real-world latency.

### Option 9: timer-driven WASAPI experiment

1. Close CS2, Mumble and other audio clients. Plug in the EPOS H3.
2. Run PowerMix.exe, choose **9**, and select the physical Realtek Microphone and Headphones.
3. Use defaults (5 seconds per sweep, 30 seconds per paired verification) and type YES. Wait several minutes; share **PowerMix-report-lowlevel-*.json** privately.
4. The lab compares the dedicated-thread event-driven baseline (silent flag and explicit zero PCM playback) to timer-driven exclusive mode (1 ms or 0.5 ms one-shot waitable timer, explicit zero PCM). It sweeps queue targets from 2 to 10 ms, with different device-period/capacity requests. The renderer only fills missing frames up to the target, not the entire allocated capacity. Capture is compared using actual returned packet sizes and timestamps.
5. Reports include pre/post-write padding percentiles, actual transferred frames, poll timing, zero-padding/starvation indicators, and driver clock progression. The timer candidate requires 99–101% frame/clock progression with no discontinuities, timestamp errors, zero padding after warmup or wait timeouts. The stricter grade additionally requires no late timer wakes and MMCSS. The independent-thread duplex verification measures time overlap. No live voice, game audio, physical acoustic latency measurement or driver install is involved. The existing event baseline retains 0.1.2's less restrictive clock tolerance; compare raw measurements rather than treating grades as identical.

### Option 10: Kernel Streaming and WaveRT discovery

Choose **10**, select the same physical endpoints, and type **ALLOCATE** for an explicit stopped-pin buffer experiment (or Enter for read-only inventory). Close other audio clients beforehand. Export **PowerMix-report-ks-*.json**. The program enumerates present KS audio filters and queries pin dataflow, communication, counts, streaming interfaces and mediums. The optional allocation experiment attempts 1/2/3/5/10 ms cyclic buffers only if a unique host pin matches the selected endpoint's exact connected topology ID; if uncertain it skips, rather than guessing based on a device name. It checks STOP state, queries notification support, attempts the driver buffer property, reads hardware-latency metadata and checks whether the position register can be mapped. It never starts the KS pin, reads/writes the mapped DMA buffer, dereferences a hardware register or changes a device setting. Allocations are released with the pin. The report omits unique device IDs, paths and pointers. An allocation or mapped register is not a functional streaming test or actual latency measurement. Direct WaveRT ring streaming is deferred until we know the driver's capabilities. No new or modified device drivers needed.

CLI: `PowerMix.exe --lowlevel MIC_INDEX HEADPHONE_INDEX [SWEEP_SECONDS] [VERIFY_SECONDS]` or `PowerMix.exe --ks-scan MIC_INDEX HEADPHONE_INDEX [--allocate]`.

## v0.1.2 — Exclusive Tuning Lab

The Lenovo 0.1.1 test validated 160-frame capture (3.333 ms) and 240-frame playback (5 ms) at 48 kHz stereo PCM16 simultaneously. The advertised 3 ms render period opened but stalled. This release searches intermediate periods; it does not assume 3 ms is achievable.

### Start here: no VB-Cable or extra hardware

1. Close CS2, Mumble, media apps and other audio clients. Plug in the EPOS H3.
2. Run PowerMix.exe and choose **8 — Exclusive latency tuning (recommended)**. Select the physical **Microphone (Realtek(R) Audio)**, then **Headphones (Realtek(R) Audio)**.
3. Use the defaults: 3 seconds per sweep, 30 seconds per verification phase, 1 synthetic CPU worker. Choose 0 workers for no synthetic stress. Type YES.
4. Allow several minutes. The console shows each tested buffer and result. The program temporarily exclusively owns the endpoints. Output is silence, mic samples discarded, no settings changed or recording uploaded. Ctrl+C exits and releases devices but does not save an unfinished report.
5. Share the generated **PowerMix-report-tuning-*.json** privately. Repeat on the other PC when appropriate.

CLI: `PowerMix.exe --tune MIC_INDEX HEADPHONE_INDEX [SWEEP_SECONDS] [VERIFY_SECONDS] [WORKERS]`. Run --scan first; indices are not permanent.

### Algorithm and limitations

- Picks the first common supported rate in 48/44.1/96 kHz order. Sweeps at 0.25 ms intervals from the driver's minimum through 5 ms (plus longer fallback periods up to 20 ms); tracks alignment and skips repeat actual buffer sizes within a format/method. Tests up to two capture and three render PCM/float layout variants, retaining up to two functional periods per tested variant. Also compares the preferred render format with explicit zero PCM rather than the silent-buffer flag. All playback is silent.
- Short trials check actual transferred-frame progression (95–105% of nominal), per-endpoint stalls even if the other stream remains active, callback lateness, timestamps, discontinuities, and IAudioClock position/QPC progression when available. An endpoint with no callback for 500 ms aborts that trial. Unreadable clocks cannot receive a strict recommendation. The audio thread uses MMCSS, and driver clock queries are throttled to roughly 20 Hz.
- Tries up to six candidate pairs ordered by nominal combined period, including conservative alternatives. Each pair is verified for the selected duration without stress, then with the selected normal-priority synthetic CPU workers if enabled and the idle phase functionally passes. A strict recommendation requires sustained frames, no late callback indicators/errors/timeouts, MMCSS, and verified clocks in both requested phases. A functional candidate with warnings is listed separately for review. Search is bounded, not proof of a global minimum. If no pair passes, the report explicitly says so.
- One synthetic worker is partial CPU pressure, not a CS2 frame-time or GPU test. Clock position and buffer periods are driver/software observations, not actual acoustic timing. The release has no voice engine or PowerMix virtual sound card yet. No third-party virtual cable is required for this test. Original options 1–7 remain optional.

## v0.1.1 — Advanced Latency Lab

This release is a controlled experiment for the Realtek 10 ms shared / advertised 3 ms exclusive period found on the Lenovo and Acer. Start with the Lenovo. It is not yet a LAN voice client.

### First test: exclusive and simultaneous diagnostics

1. Close CS2, Mumble, media players, and other programs using your headset. Plug in the EPOS H3. Set your headset microphone and headphones to 48 kHz if convenient (PowerMix does not change their settings).
2. Run PowerMix.exe, choose **6 — Advanced mic + headphones**.
3. Select **Microphone (Realtek(R) Audio)** and **Headphones (Realtek(R) Audio)** in that order. Do not choose Microphone Array. Type YES; use 5 seconds per run initially.
4. Wait for the report. Exclusive trials temporarily reserve the device. No audible test tone or microphone monitoring occurs. Other audio may be interrupted. Repeat with 30 seconds per run under representative CPU load if desired; CS2 cannot play directly to an exclusively owned headphone endpoint.
5. Send the advanced JSON report privately. A failed mode is recorded and the application releases its streams before proceeding.

The format matrix queries mono/stereo capture and stereo render at 48/44.1/96 kHz, PCM16/24/32, 24-valid-in-32, and float32 (standard/extensible as applicable). It also queries shared minimum periods for Other, Communications, GameChat and GameMedia categories, with and without raw mode. Exclusive trials actually initialize event-driven WASAPI and stream at the advertised minimum and longer candidate periods, including buffer-alignment retry. Search is bounded to three started trials per rate per endpoint, taking the first strict stable candidate per rate. Paired tests compare standard shared, raw shared, exclusive capture/shared render, shared capture/exclusive render, and exclusive duplex using the first stable exclusive candidate. Period, sample rate, buffer size, driver latency, callback timing, capture packet age, timestamps and starvation indicators are exported. Strict stable is intentionally conservative; a late callback is an indicator, not a proven hardware dropout. Driver and buffer figures are NOT an acoustic latency measurement.

### Second test: experimental game audio bridge (optional)

Only use after completing the silent diagnostics. The bridge forwards actual stereo game audio from an **existing** VB-Audio CABLE Output recording endpoint into a physical headphones endpoint opened in WASAPI exclusive mode. No new driver is installed, no Windows defaults are changed, and no code is injected into CS2. Use the Lenovo's installed cable.

1. Lower your headset volume. Make sure Windows **Listen to this device** is OFF for CABLE Output and the microphone. Stop Mumble and other software using the endpoints.
2. In Windows Settings > System > Sound > Volume mixer, set CS2's output to **CABLE Input (VB-Audio Virtual Cable)** (or select CABLE Input in the game if available). Do not change the system default unless you intend all system audio to go through the bridge. If CS2 cannot switch live, restart the game.
3. In PowerMix choose **7**, select physical headphones, physical microphone, then **CABLE Output**. The cable recording endpoint must be stereo PCM/float at 48 or 44.1 kHz; its sample rate must match an exclusive stereo playback format. Prefer 48 kHz. Start at 20% gain and 60 seconds. Type YES.
4. Play in an offline practice session during the timed test. Check positioning, clicks, dropouts, and perceived responsiveness. The microphone is simultaneously opened (exclusive where initialization succeeds; shared fallback) and discarded, never mixed locally. A missing microphone stream is explicitly reported.
5. When the test ends, restore CS2 output to your Realtek headphones. If you stop early with Ctrl+C, the process exits and releases its devices; the in-progress report is not saved.

The prototype has a single event-driven MMCSS audio thread and bounded stereo FIFO. It does not block the physical render stream waiting for game audio. Overflows drop oldest frames; underruns render silence. There is no resampler or smooth clock-drift controller in this build. The report contains selected periods, bridge queue peak, dropped/missing frames, capture packet age and callback timing. These are software indicators, not input-to-ear CS2 latency. Exclusive playback is experimental: if no matching format initializes, the test reports failure without changing Windows routing. Restore the game output yourself. No voice engine, custom virtual driver, automatic CS2 routing, or acoustic latency guarantee yet.

CLI: `PowerMix.exe --advanced MIC_INDEX HEADPHONE_INDEX [SECONDS]` (explicit command opens exclusive streams; scan first).

## v0.1.0 — Original Latency Lab (still available)

The first milestone is diagnostic only. PowerMix measures the existing sound device and network before we build the voice engine. It does not replace Mumble yet, route audio through a virtual device, or force low-latency settings on other applications.

### Quick start (Windows 10/11, x64)

1. Download the portable Windows artifact from the latest successful [Windows build](https://github.com/The-Power-0/PowerMix/actions/workflows/windows.yml) (GitHub sign-in may be required for artifacts).
2. Extract it to a writable folder and run PowerMix.exe. No installation or administrator rights required.
3. Choose **Scan audio devices**. Find your actual wired headphones and headset microphone (e.g. Headphones and Microphone, Realtek Audio). Do not choose Virtual Cable, an internal microphone array, HDMI or a broadcast endpoint unless you intend to test it.
4. Choose **Test a selected audio device** for each selected physical endpoint. The program runs standard/default, standard/minimum, raw/default and raw/minimum shared-mode tests. Five seconds per mode is the default. Repeat with 30–60 seconds per mode while gaming (prefer an offline practice session).
5. Share the scan and both probe JSON reports from each PC privately. The reports contain audio endpoint names but no audio samples, computer name, endpoint identifiers or LAN address.
6. After testing audio, use the LAN benchmark in both directions.

### Command-line usage

Open PowerShell in the extracted directory:

    .\PowerMix.exe --scan
    .\PowerMix.exe --probe 1 5
    .\PowerMix.exe --probe 2 30
    .\PowerMix.exe --help

The endpoint numbers depend on the current device list. Always scan again after a headset is plugged in or device configuration changes; check the numbered name before opening a stream. The interactive menu lists the endpoints immediately before selection.

To test the network, use **ipconfig** to locate each PC's Ethernet IPv4 address. Start a listener on the receiving PC by substituting its actual private address:

    .\PowerMix.exe --listen 10.0.0.20 120

On the other PC:

    .\PowerMix.exe --ping 10.0.0.20

Switch roles for the reverse direction. The temporary listener binds only to the explicitly chosen private IPv4 address, on UDP port 47470. If Windows Firewall asks, allow only the trusted private network if you choose to; the application does not modify firewall settings. Stop other diagnostic listeners when finished. A listener exits automatically or with Ctrl+C. No Internet, audio or permanent service is involved. The diagnostic protocol is **not encrypted/authenticated voice transport**; it sends only a fixed-size nonce/sequence probe and echoes the same size. Do not port-forward it.

### What we measure

- Active capture/render endpoints and default roles (read-only).
- Shared-mode native mix sample rate, channels, container bits.
- Supported minimum, default, fundamental and maximum engine periods in frames and milliseconds, along with the instantaneous current engine period.
- Raw mode query success/failure, and actual stream initialization results. Raw mode is a request, not proof that every driver or hardware stage has zero processing.
- Native driver device periods and exclusive-mode PCM16 48 kHz format support; these are capability queries only in the original scan/probe options. Option 6 separately performs explicit exclusive tests.
- Actual shared-mode requested versus current period, allocated buffer, maximum stream latency reported by the driver, callback timing and timeout counts.
- Capture discontinuities and timestamp errors, render zero-padding observations (possible starvation, not definitive glitch counts), test-thread CPU time, optional device-clock-versus-QPC estimate.
- UDP round-trip percentiles, packet loss and successive RTT variation. One-way latency is **not** measured by dividing RTT; asymmetric paths are possible.
- Offline two-channel acoustic arrival-offset estimation for a compatible recording.

**A successful minimum-period test is a candidate, not a latency guarantee.** Windows may report a supported period that fails to initialize due to another active client or driver behavior, or may select a different current period. The stable-candidate flag requires matching requested and active period, sample transfer and no observed timeouts/discontinuities/zero-padding indicators during that test. Tests use silence on playback and discard microphone samples immediately. No mic audio is monitored, persisted or transmitted.

The original option 2 test opens one endpoint at a time; it does not validate full-duplex voice performance, DPC/ISR timing, game frame times or real analog-to-analog latency. Short samples cannot establish long-term stability. Repeat under representative load. Shared audio-engine period requests may temporarily affect other applications using the same endpoint; stop if you hear glitches. No permanent device, enhancement or sample-rate settings are modified.

### Acoustic comparison (optional)

If a synchronous stereo PCM16 WAV recording is available with the original acoustic reference on the left channel and the receiving headset sound on the right channel, run:

    .\PowerMix.exe --correlate "C:\path\comparison.wav"

Use a 0.25–10 second stereo recording at 8–192 kHz with a distinct nonperiodic signal (speech or a tap), clear audio in both channels and limited crosstalk. The tool searches a +/-100 ms lag using normalized correlation and rejects weak/ambiguous peaks. A positive value means the right channel arrives later. This is a **relative arrival offset**, not automatically absolute mic-to-headphone latency; microphone placement and recording geometry matter. A normal mono phone recording does not provide the two independent channels required by this method. No extra hardware is required for scan, stream and LAN tests. A reliable acoustic test with existing devices will be developed alongside the real voice engine. Do not assume low latency based on these diagnostic reports alone.

### Build from source

Visual Studio 2022 with the Desktop Development with C++ workload and a recent Windows 10/11 SDK:

    cmake -S . -B build -A x64
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure

The portable core tests also compile on Linux (the application requires Windows).

### Roadmap

| Milestone | Focus |
| --- | --- |
| 0.1.0 | Latency Lab, device discovery, shared-mode tests, LAN diagnostics |
| 0.1.1 | Advanced exclusive and paired tests, experimental VB-Cable bridge |
| 0.1.2 | Fine exclusive-period tuning, clock progression and synthetic CPU verification |
| 0.2.1 | Voice reliability, sequence telemetry and bounded rate correction |
| 0.2.0 | Experimental direct LAN voice, supported exclusive audio backend |
| 0.1.13 | Final idle/load validation, optional local chirp calibration |
| 0.1.12 | Precision scheduling, corrected shadow model, WASAPI/native pairing |
| 0.1.11 | Paired cyclic cursors, shadow lead targets, mixed duplex reliability |
| 0.1.10 | Exact-size playback controls, cyclic allocation, PCM format sweep |
| 0.1.9 | Independent render packet polling, adaptive profiles, exploration grading and retries |
| 0.1.8 | Validated mapped position register, bounded polling and render-first trials |
| 0.1.7 | Legacy cursor progression verification and deferred playback priming |
| 0.1.6 | Active isolated WaveRT notification streaming, engine role resolution and diagnostic fallback |
| 0.1.5 | Isolated scheduling worker recovery, incremental journal and adapter physical-link resolution |
| 0.1.4 | Directional KS topology mapping, sub-ms WaveRT allocation, device clock and scheduling lab |
| 0.1.3 | Timer-driven exclusive partial writes, KS/WaveRT stopped-pin capability probes |
| 0.2.0 | Direct peer-to-peer PCM voice, secure transport, shared playback |
| 0.3.0 | Adaptive buffering, packet loss handling, clock drift correction |
| 0.4.0 | Same-room acoustic synchronization and measured end-to-end validation |
| 0.5.0 | Zero-added-buffer game/voice application mixing |
| 0.6.0+ | Profiles, optional DSP, server-independent room discovery and integrations |

Core principles: no mandatory audio routing, no custom kernel drivers, event-driven processing, no continuous disk writing or telemetry, and no game injection. Target is sub-5 ms microphone-to-headphone on compatible wired LAN hardware, measured rather than assumed.

### Technical references

- [Microsoft IAudioClient3](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nn-audioclient-iaudioclient3)
- [InitializeSharedAudioStream](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient3-initializesharedaudiostream)
- [GetStreamLatency](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-iaudioclient-getstreamlatency)

MIT — see LICENSE.

