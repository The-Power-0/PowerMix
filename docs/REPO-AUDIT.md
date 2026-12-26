> Historical audit: the experimental first-party kernel driver has since been retired; the current route is Virtual Cables + signed USB/IP. See the [current signing plan](PRIVATE-SIGNING.md).

# PowerMix repository audit — 2026-12-25

## Baseline
- main: e05f6fdf0851fbbfb8d3648a9654e932e263810e (0.3.0 driver WDK fixes).
- experimental/virtual-cables: 9f0a0efa7f94c3afe2a17465ff41e5cfd32bbeff (pinned companion, original installer disabled).
- experimental/mixamp-ui: 68b56e2ffc8958f7dd7cd1a4d78d9ff27e297358 (local GUI and game gain). Latest Windows build #41 succeeded: https://github.com/The-Power-0/PowerMix/actions/runs/51747208648
- No published GitHub releases or open issues at audit time. The UI branch is the continuation baseline; both experimental branches and main are preserved.
- Baseline portable core and mixer tests passed locally with g++.

## Implemented vs verified
- 0.2.0 physical exclusive LAN voice personally tested on Lenovo/Acer (3 ms capture, 5 ms render periods, perceived near-zero delay; not acoustic measurements).
- 0.2.1/2 adaptive queue/clock correction, persistent peer sessions and reconnect implemented, not personally retested.
- 0.3.0 first-party WaveRT source and local route exist, unsigned development driver: no runtime evidence of loading, endpoint identity or CS2 operation.
- Skydive's Virtual Cables branch builds pinned BSD-2-Clause upstream bc13392265f24080204885b31ac79bf395c41e9b, has isolated cable pair 01 (game), 02 (mic feed). Basic Sound loopback/isolation observations only, no combined CS2/voice test. It uses a Microsoft-signed-driver candidate USB/IP transport with built-in USB Audio Class; third-party dependency, not a PowerMix-owned driver. The upstream companion installer is unsigned/unverified and its unsafe download path was disabled. Free upstream had memory/drift complaints; runtime validation mandatory.
- Skydive's UI branch has atomics, local microphone/game gain, mute and a mixer primitive, but no LAN integration; README incorrectly said no GUI. The local diagnostic route uses bounded trimming, not continuous rate correction for game/mic feed. Direct physical ownership must stay single.
- LAN voice is plaintext and unauthenticated, private trusted LAN only. No injection, game-memory access, Internet service or automatic microphone transmission on app startup.

## Release gates
- 0.4.0: integrate virtual local paths and LAN voice on one exclusive physical duplex path. Keep local game and mic functional without a peer. Mix only incoming voice into headphones, never into virtual mic. Test isolation, stop, disconnect and reconnect.
- 0.5.0: usable native GUI, pinned signed USB/IP bootstrap, bundled pinned companion, installer and explicit consent. Driver-install failure cannot be reported as success. No unsigned kernel packages, no signature/security bypass.
- Validate driver package on Windows, endpoint enumeration/identity, CS2 game/mic and directional stereo, two-PC LAN voice, sustained load, CPU/frame timing, drift, disconnect and uninstall. Verify actual acoustic latency separately.
- No promise of public production readiness until these gates pass. First-party PowerMix-owned driver remains a separate signing and verification track.
