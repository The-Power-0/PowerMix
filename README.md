# PowerMix

**Native Windows audio control and ultra-low-latency LAN voice — without additional hardware.**

## v0.1.0 — Latency Lab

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
- Native driver device periods and exclusive-mode PCM16 48 kHz format support; these are capability queries only. We deliberately do not take exclusive ownership of a headset that CS2 may be using.
- Actual shared-mode requested versus current period, allocated buffer, maximum stream latency reported by the driver, callback timing and timeout counts.
- Capture discontinuities and timestamp errors, render zero-padding observations (possible starvation, not definitive glitch counts), test-thread CPU time, optional device-clock-versus-QPC estimate.
- UDP round-trip percentiles, packet loss and successive RTT variation. One-way latency is **not** measured by dividing RTT; asymmetric paths are possible.
- Offline two-channel acoustic arrival-offset estimation for a compatible recording.

**A successful minimum-period test is a candidate, not a latency guarantee.** Windows may report a supported period that fails to initialize due to another active client or driver behavior, or may select a different current period. The stable-candidate flag requires matching requested and active period, sample transfer and no observed timeouts/discontinuities/zero-padding indicators during that test. Tests use silence on playback and discard microphone samples immediately. No mic audio is monitored, persisted or transmitted.

The test opens one endpoint at a time; it does not validate full-duplex voice performance, DPC/ISR timing, game frame times or real analog-to-analog latency. Short samples cannot establish long-term stability. Repeat under representative load. Shared audio-engine period requests may temporarily affect other applications using the same endpoint; stop if you hear glitches. No permanent device, enhancement or sample-rate settings are modified.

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
