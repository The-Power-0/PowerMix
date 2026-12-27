<div align="center">

<img src="assets/PowerMix-logo.svg" alt="PowerMix — red and silver Power audio branding" width="520" />

# PowerMix

**Hear the game. Hear your team. Stay in the moment.**

Native Windows game-audio mixing and ultra-low-latency peer-to-peer LAN voice — built for the way you play together.

[![Download](https://img.shields.io/badge/Download-0.12.0%20Alpha-DC1734?style=for-the-badge&logo=github&logoColor=white)](#download)
[![Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-30303B?style=for-the-badge&logo=windows&logoColor=white)](#compatibility)
[![LAN Voice](https://img.shields.io/badge/Feature-LAN%20Voice-DC1734?style=for-the-badge)](#lan-voice--rooms)
[![MIT](https://img.shields.io/badge/License-MIT-506B84?style=for-the-badge)](LICENSE)

*Part of [The Power](https://github.com/The-Power-0) software family. Independent software, not affiliated with Valve, Microsoft or Astro.*

[Download](#download) · [Features](#features) · [How it works](#how-it-works) · [Setup](#installation) · [Compatibility](#compatibility) · [Development](#development)

</div>

---

## Start here

PowerMix is a **software game-and-voice mixer for Windows**. It brings the controls of a dedicated gaming mixamp into your existing PC and headset: balance game audio, chat and microphone levels from one native desktop app.

For two players on the same private network, PowerMix adds direct LAN voice without a separate voice server or internet relay. It was born from a simple goal: talking to someone sitting next to you should feel natural, not delayed.

| What you want to do | Where to start |
| --- | --- |
| Install the newest PowerMix desktop build | [Download](#download) |
| Balance game audio, voice and microphone | [Features](#features) |
| Talk to another PC on the same network | [LAN voice & rooms](#lan-voice--rooms) |
| Choose PowerMix audio devices in your game | [Installation](#installation) |
| Check how latency and virtual audio work | [Architecture & performance](#architecture--performance) |

## Download

**[PowerMix 0.12.0 Alpha — Windows x64 Setup](https://github.com/The-Power-0/PowerMix/releases/download/v0.12.0-alpha/PowerMix-0.12.0-alpha-Setup-x64.exe)**

[GitHub Releases](https://github.com/The-Power-0/PowerMix/releases) · [Release notes & checksums](https://github.com/The-Power-0/PowerMix/releases/tag/v0.12.0-alpha)

**Current release:** `0.12.0-alpha` adds Competitive Mode with automatic CS2 detection, background meter suspension and engine health telemetry. Connection Intelligence and all low-latency routing remain intact.

[![Windows build](https://github.com/The-Power-0/PowerMix/actions/workflows/windows.yml/badge.svg?branch=development%2Fmixamp-release)](https://github.com/The-Power-0/PowerMix/actions/workflows/windows.yml)

The release pipeline checks native Windows compilation, automated regression tests, companion tests, dependency verification and private signing. This is an **alpha test release**, not a certified or publicly trusted Windows application. Physical endpoint renaming, crash recovery and combined in-game audio performance still require verification.

<details>
<summary><strong>Installer, signature and dependency details</strong></summary>

- The installer, PowerMix.exe and PowerMixLocalUI.exe use The-Power-0's private, self-signed Authenticode certificate. This is not a publicly trusted publisher identity. SmartScreen may still warn, and the certificate is not automatically added to Windows trust stores. Consult the [signing notes](https://github.com/The-Power-0/PowerMix/blob/development/mixamp-release/docs/PRIVATE-SIGNING.md) and independently verify the certificate fingerprint before choosing to trust it.
- Setup downloads the pinned USB/IP 0.9.8.1 vendor installer only when required, verifies its SHA-256 and Authenticode validity, and preserves healthy existing installations. Dependency repairs need explicit approval; installation may require a reboot.
- The virtual cable companion and Inno uninstaller are not signed by the PowerMix certificate. No test signing, Secure Boot changes, or custom unsigned kernel driver are required.
- Installers and development artifacts serve different purposes. Use the release installer for the complete desktop experience; a standalone experimental build does not provision the dependency.

</details>

## Competitive Mode

Use the Competitive button in the header to choose Auto CS2 (default), Always or Off. While the selected competitive policy is active and PowerMix is not foregrounded, the display-only meters pause and the UI timer drops to 500 ms. Minimized windows also pause meters; foregrounding restores them. Device preparation and mic calibration keep their fast timer. Audio processing, hardware periods, virtual routing and LAN packet timing are unaffected.

Save a custom CS2 mixer and opt into automatic mixer switching from the same menu. The Audio engine health item shows software frame progress, submission cadence, endpoint periods and recovery counters. These are not acoustic latency measurements or proof of improved in-game FPS.

## Advanced Mixing

- **Balance:** Move left for game or right for voice. Center preserves your independent game and chat gains.
- **Advanced → Voice ducking:** Optional light, medium or strong game attenuation while audible remote voice is playing. Off by default.
- **Room / peer listening volume:** Choose a trim for the selected room or manual peer IP; it is recalled for that connection. The app still supports one remote peer.
- **Game mixers:** Set your desired game/chat/master levels, balance and ducking, then select Advanced → Save current mixer for CS2 or another EXE. Enable automatic switching to activate saved mixers while those programs run and restore the normal mixer on exit. Up to 16 ASCII executable basenames; if multiples run, the active game retains priority. This does not change mic, EQ, devices or game settings.
- **Global shortcuts:** Enable from Advanced. Ctrl+Alt+F6/F7 adjust master volume, F8/F10 shift balance toward game/voice, F9 centers, F11 toggles microphone mute. If any key is unavailable, registration is rolled back.

## Features

| Feature | Experience |
| --- | --- |
| **Game & voice mixer** | Independent game, LAN chat, master output and microphone gain, with live level meters and microphone mute. |
| **Advanced Mixing** | Separate game/chat balance, per-room peer volume, voice ducking, executable-based mixer profiles and optional global shortcuts. |
| **Exclusive headset audio** | Dedicated WASAPI streams for the selected physical headphone and microphone devices, where supported. |
| **Direct LAN voice** | Peer-to-peer two-PC communication designed to minimize buffering and network overhead. No central voice server. |
| **Automatic rooms** | Join the same room code on two LAN-connected PCs, or select manual IPv4 pairing. |
| **Managed virtual audio** | PowerMix starts and stops its own background companion without a separate application window. |
| **Branded virtual endpoints** | Attempts to name the game and captured microphone routes PowerMix Headphones and PowerMix Microphone; original Windows names remain usable if branding is unavailable. |
| **Resource-conscious design** | Native C++ Windows interface, independent audio workers, bounded buffers and no additional web UI runtime. |
| **Session diagnostics** | Local report with stream and timing counters to help diagnose routing, jitter and audio continuity. |

## How it works

PowerMix sits between the game and your physical headset. Game audio and received LAN voice are combined for listening, while your physical microphone is routed separately to the game and your explicitly authorized LAN peer.

```mermaid
flowchart LR
    Game["Game / CS2 audio"] --> Virtual["PowerMix Headphones"]
    Virtual --> Mixer["PowerMix mixer"]
    Peer["Other PowerMix PC"] <-->|"Direct LAN voice"| Voice["LAN voice engine"]
    Voice --> Mixer
    Mixer --> Headphones["Physical headphones"]
    Mic["Physical microphone"] --> MicGain["Microphone gain / mute"]
    MicGain --> Vmic["PowerMix Microphone"]
    MicGain --> Voice
    Vmic --> GameChat["In-game microphone input"]
    classDef audio fill:#282833,stroke:#a3a3b8,color:#fff
    classDef power fill:#481724,stroke:#e51d3d,color:#fff
    class Game,Peer,Headphones,Mic,GameChat audio
    class Virtual,Mixer,Voice,MicGain,Vmic power
```

The incoming game and LAN audio are not deliberately mixed into the virtual microphone. PowerMix does not inject code into CS2 or interact with game memory; it operates through normal Windows audio devices. Game compatibility and competitive-platform approval are not implied.

### LAN voice & rooms

**Two PCs. One room code. No voice server.**

1. Open PowerMix on both network-connected Windows PCs.
2. Select the physical microphone and headphones on each.
3. Enable **LAN voice** and choose **Auto room**.
4. Use the same room identifier on both PCs (HOME by default), or generate and share a unique code.
5. Select **Start mixing** and confirm the LAN voice session.

Local game mixing continues while waiting for the other player. If discovery is unavailable, use **Manual IP** and enter the two private IPv4 addresses. The current room engine supports two PCs, not group-call rooms. Changing the peer requires restarting the session.

LAN voice is currently unencrypted and room codes are discovery identifiers, not authentication credentials. Use only a trusted private LAN, allow Windows firewall access for private networks when needed, and do not port-forward the service.

## Installation

1. Download the release installer and verify its checksum.
2. Run Setup. Keep the default installation directory for endpoint branding and approve signed USB/IP dependency installation if needed. Reboot if prompted.
3. Open PowerMix. Approve Windows administrator access if requested for virtual device attachment; the companion runs in the background.
4. Select your actual headset microphone and headphones in PowerMix. Wait for virtual audio to become ready.
5. Select **Start mixing**. Enable LAN voice only when desired.
6. In your game's audio options or Windows per-app audio settings, select the two public PowerMix endpoints.

### Game audio devices

| Purpose | Branded name | Original fallback |
| --- | --- | --- |
| Game / CS2 output | PowerMix Headphones | Speakers (Virtual Cable 01) |
| Game / CS2 microphone | PowerMix Microphone | Microphone (Virtual Cable 02) |

The internal mic feed and game capture endpoints are routing components, not devices to select for normal gameplay. Keep Windows **Listen to this device** disabled on them to avoid feedback.

The existing 0.7.1 companion advertises branded USB product and terminal names. The elevated attach broker also attempts to rename the Windows endpoint description using the optional version-specific Windows naming policy and verifies the result. Windows can retain old adapter labels (especially after an upgrade); either name is accepted for routing. No signed driver modification is needed. If a cached label persists, Windows Sound settings also supports manual renaming.

**Stop mixing** releases the physical audio streams while leaving managed virtual devices available. **Stop virtual audio** explicitly stops the managed companion when idle; exiting PowerMix also closes its owned companion. A separately started companion is not taken over. An unexpected termination triggers a bounded recovery attempt.

### Compatibility

| Requirement | Details |
| --- | --- |
| Windows | Windows 10 version 1903 or later / Windows 11 · x64 |
| Headset | Compatible playback and microphone endpoints; wired headset recommended for low latency |
| Network | Trusted private IPv4 LAN for two-PC voice; wired Ethernet recommended |
| Virtual audio | Windows USB Audio and pinned signed USB/IP transport (Setup handles provisioning) |
| Hardware | No dedicated external mixamp required |

Physical audio format support and exclusive-mode availability vary by device. Exclusive streams can prevent other applications from opening the same physical headset directly while mixing is active. Re-select physical devices if you change headsets; after shutting down virtual audio, restore your normal game audio device as needed.

## Architecture & performance

PowerMix is designed to leave the game's resources for the game itself.

| Component | Design |
| --- | --- |
| Physical audio | Event-driven, exclusive WASAPI with requested low-latency periods (3 ms microphone, 5 ms headphone where supported). |
| Game route | Bounded stereo FIFO, packet-aware timing and silence-aware transient handling; separate from the voice queue. |
| LAN voice | 48 kHz mono PCM, 3 ms packet blocks, independent receive queue, clock correction and reconnection. |
| Virtual transport | Pinned Virtual Cables user-mode companion over signed USB/IP and Windows USB Audio; no VB-Audio installation required. |
| Mixer | Separate game, chat, mic and master controls with independent audio workers. |
| Diagnostics | Local session reports; no continuous audio recording or cloud telemetry. |

Requested stream periods and buffer targets are not end-to-end acoustic latency measurements. Early two-PC listening tests reported very low perceived voice delay; current combined game/voice acoustic latency, CPU overhead under gameplay and long-session compatibility remain to be measured.

## Diagnostics & support

If sound is missing or interrupted, confirm virtual audio is ready, select the physical headset in PowerMix and verify the game's public PowerMix endpoints. Stop other applications using exclusive physical streams. If a device is missing, use **Refresh devices** or explicitly restart virtual audio while stopped.

After a normal mixing session, select **Reports** to open the local diagnostics folder at `%LOCALAPPDATA%\PowerMix`. Include your release version, Windows version, headset, symptom and relevant `last-mix-report.json` in a private bug report if needed. Review reports for identifying details before sharing.

- [GitHub Issues](https://github.com/The-Power-0/PowerMix/issues)
- [Release history](https://github.com/The-Power-0/PowerMix/releases)
- [Alpha validation guide](https://github.com/The-Power-0/PowerMix/blob/development/mixamp-release/docs/ALPHA-VALIDATION.md)

## Development

The current desktop application lives on [`development/mixamp-release`](https://github.com/The-Power-0/PowerMix/tree/development/mixamp-release). The default branch retains the initial experimental latency lab and historical driver work; it is not the source of the current desktop release.

Build the current application from the release branch using Visual Studio 2022, the Desktop Development with C++ workload and Windows SDK:

```powershell
git clone --branch development/mixamp-release https://github.com/The-Power-0/PowerMix.git
cd PowerMix
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The repository includes portable logic tests, Windows diagnostic tools and the workflows for building the pinned companion and installer. See the [Windows CI workflow](https://github.com/The-Power-0/PowerMix/actions/workflows/windows.yml), [changelog](https://github.com/The-Power-0/PowerMix/blob/development/mixamp-release/CHANGELOG.md) and [development history](DEVELOPMENT-HISTORY.md) for archived milestone notes and lab instructions.

## License & acknowledgements

PowerMix's own source is licensed under [MIT](LICENSE). The companion uses the upstream [Virtual Cables](https://github.com/tarekwasfy01/Virtual-Cables) project (BSD-2-Clause), with pinned source patches, and [USB/IP-Win2](https://github.com/vadimgrn/usbip-win2) as the separately installed transport dependency. Their respective licenses and notices apply. The early SysVAD experiments remain in project history under their applicable terms.

---

<div align="center">

**PowerMix** · Built for playing together.

[The Power software family](https://github.com/The-Power-0) · [Releases](https://github.com/The-Power-0/PowerMix/releases) · [Issues](https://github.com/The-Power-0/PowerMix/issues)

</div>

### Microphone clarity (0.8.0)
Start mixing and use **Auto calibrate**: type/click for three seconds, wait for the prompt, then speak normally for three seconds. If speech and noise overlap, move the microphone closer or lower its hardware gain. The gate defaults on at -38 dB; its threshold and mic gain are saved locally. Gate bypass is live, Voice tone adds optional rumble filtering, light presence EQ and compression, and Monitor plays a quiet local sidetone (off by default). Raw mic bypass excludes processing and gain, but never mute. The gate attenuates quiet noise; it cannot isolate clicks during speech. Neither the gate nor tone introduces audio buffering; the optional monitor has its own bounded local queue. The 48 kHz path, 3 ms PCM packets and existing route buffer sizes are preserved. Drift correction is smoothed, and actual missing/trimmed LAN packet transitions are tapered. Acoustic latency and perceived improvement require physical testing.

### Playback Clock Stability (0.8.1)
The 48 kHz desktop mixer starts with the proven 5 ms exclusive event-driven headphone profile. It continuously compares submitted frames against monotonic elapsed time and samples WASAPI IAudioClock. A severe throughput deficit (such as the Lenovo's measured 38.9k frames/s) or two consecutive marginal windows cause the headphone stream alone to reopen. Recovery first tries exclusive padding-aware high-resolution timer playback with a 6 ms fill target, then bounded 6/8/10 ms event-driven periods where supported. Only an unhealthy endpoint receives a different profile. The LAN wire format, 3 ms packet size, microphone processing and configured game/microphone FIFO sizes are unchanged. The existing voice playout bound follows the active render quantum. The fallback can add a few milliseconds of playback latency and briefly interrupt headphone audio; it does not change the microphone or peer session. Reports include each attempted profile, throughput windows, hardware-clock progression, recoveries and lock contention. Real headset validation remains required.
