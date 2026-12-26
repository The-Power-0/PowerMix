# PowerMix 0.6.0 Windows validation (not yet performed)

Use a noncritical Windows 10/11 x64 test machine or VM first. The installer is an alpha application package; a privately signed build is not publicly trusted code signing. It downloads a pinned USB/IP vendor package and requires valid Authenticode plus normal kernel code integrity; it does not change Windows security configuration. The first-party driver is retired. Private self-signed builds require independent certificate trust; the published alpha remains unsigned.

## Desktop UI smoke checks
Check 100%, 125%, and 150% scaling; keyboard Tab navigation, all four sliders, live meters during audio, mute indicator, Start/Stop state, Report button, disabled controls while mixing, and duplicate/missing cable detection. Check the window closes safely while mixing and writes a report. Do not infer audio quality from meters.

## Install and device lifecycle
1. Install PowerMix and leave the dependency checkbox selected. Confirm vendor setup runs only after successful verification. Reboot when requested. Repeat setup and verify it skips download for the healthy signed controller. Simulate a leftover executable / unhealthy device in an isolated VM and verify repair is not silent. Verify USB/IP driver in Device Manager, check driver provider/signature, and check Windows Security settings remain unchanged. Do not proceed if any unexpected security prompt or kernel signature problem occurs.
2. Open PowerMix, click Prepare virtual audio, approve companion UAC, and wait for 01/02 devices. If driver attachment fails, inspect companion log and refresh. Existing named duplicates must be resolved manually; don't guess.
3. Select physical Realtek mic/headphones. Verify virtual audio reports Ready only when each required route is unique; mapping is automatic. Choose local-only first. Start at low master gain; ensure Windows Listen to this device is off.
4. Verify actual CS2 output stereo direction and CS2 microphone voice. The mic must never contain game audio or received chat. Check mute, volume, device removal, stop, re-start. Stop must release both physical endpoints; closing should ask the owned companion to exit and detach.
5. Uninstall PowerMix; confirm app and companion removed. Leave shared USB/IP driver installed unless separately removing it on a dedicated machine. Reinstall and test recovery.

## 0.5.4 local sound regression
Use the normal setup, no alternate options. Verify gunshot decay, footsteps and continuous audio. Inspect game_keepalive timing versus game and feed rates; quiet game audio now has an active digital-zero render source. The companion clock patch should avoid drift from late submits, but no software counter proves acoustic playback quality.
First fire individual shots separated by 1–2 seconds, listen to each decay, then sustain automatic fire and move around for two minutes. Check any missing or clipped tail. Compare game_buffer.short_burst_starts, idle_or_long_gap_frames, priming_or_rebuffer_waiting_frames, and timing.game.capture_position_gap_frames/discontinuities. Long gaps may be normal inactivity; source gaps during active sound still require isolation. 
Repeat the 0.5.1 local-only CS2 test for at least two minutes of sustained game sound. Compare audible robotic artifacts, gunshot/footstep responsiveness and stereo direction. Save last-mix-report.json after stopping normally. Check timing.effective_frames_per_second, maximum packet/event gaps, game/mic buffer underruns, drops, startup waiting and target. Inactive loopback may legitimately stop delivering packets. Check microphone independently, including mute/unmute and game/chat exclusion. No acoustic latency claim from software counters.

## Two-PC LAN
1. On Lenovo and Acer use the same 0.6.0 build, explicit LAN voice, correct local/peer IPs; allow only Windows Private firewall access. LAN voice is plaintext/unauthenticated; never port-forward.
2. Play in offline practice; verify game and chat levels independently, no game or chat into virtual mic, no accidental sidetone. Mute affects both LAN and virtual mic.
3. Disconnect one peer and confirm continuing local game/mic; reconnect and confirm clean voice resumption. Verify both local reports, audio artifacts and frame timing.
4. Run 30–60 minutes while playing on both PCs; compare frame-time distributions and sound glitches with baseline. Test sleep/resume and unplug/replug. Repeat after reboot. Quantify latency acoustically rather than adding buffer periods.

Passing CI means software compiles and deterministic tests pass, not that this checklist passed. A public release requires a validated driver installation path, actual endpoint operation, isolation and sustained CS2 performance.

## Automatic room discovery

1. On the same trusted Ethernet LAN, enable LAN voice on both PCs, select Auto room and leave HOME on both. Start one PC first; game output should continue while searching. Start the second and approve LAN voice; verify connected status and two-way voice.
2. Stop the second PC; first PC must continue local playback. Restart the second with the same IP and code; confirm reconnection without moving physical devices.
3. Generate a new code on one PC, enter it on the other, and confirm the separate room pairs. Mismatched codes should not connect. With three waiting PCs in the same room, verify ambiguity prevents an arbitrary selection; use distinct codes for separate rooms.
4. Confirm Manual IP still connects. Verify no game audio cuts and no new driver installation on a healthy existing dependency. Room codes and voice are unencrypted; allow Private firewall access only.
