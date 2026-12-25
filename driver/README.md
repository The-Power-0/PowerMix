# PowerMix Audio 0.3.0 — experimental WaveRT driver

This is a **development** driver based on Microsoft's MS-PL licensed [SysVAD sample](https://github.com/microsoft/Windows-driver-samples/tree/bc620750290b6bd463a8168ade5e54255ab9cac7/audio/sysvad). The reproducible transformation in `prepare.py` uses the pinned upstream revision, preserves its copyright notices and removes sample synthetic capture tones and file recording. See Microsoft-LICENSE.txt for the upstream license. PowerMix's original route FIFO and transformation are provided as part of this source project. This driver is not a redistribution of VB-Cable or any proprietary audio driver.

## Endpoint contract

| Endpoint | Direction | Purpose |
|---|---|---|
| PowerMix Game | render | CS2 / other game audio; engine takes the WaveRT/WASAPI loopback |
| PowerMix Microphone | capture | CS2 / other application microphone; receives only the dedicated injection route |
| PowerMix Mic Feed | render | internal user-mode engine injection stream; **never select this in CS2 or set it as Windows default** |

48 kHz PCM16 driver host format (stereo render; mono microphone), single host stream per route, separate bounded 20 ms kernel FIFOs, silence on underflow. Generic Windows shared mode may convert application formats. No physical endpoint ownership in kernel. No sample data files or networking. DRM-restricted render data is not intended to be forwarded. These are prototype audio paths, not certified for protected media or real-time latency.

Option 15 in the portable app is an isolated local two-way route lab: game loopback to exclusive physical headphones; exclusive physical microphone to Mic Feed. Game and mic routes are separate; no local mic monitoring or game-to-mic mixing. Mic PCM is accessible to local apps using PowerMix Microphone only while the explicit ROUTE test is running. No LAN voice in option 15. Option 14 retains the established LAN engine unchanged. Simultaneous game/chat mixing and integrated LAN route remain future work.

## Build (developer machine)

Windows 11 x64, Visual Studio 2022 with Desktop C++ and WDK integration, matching 26100 SDK/WDK, Python 3 and Git required. From a Visual Studio Developer PowerShell run:

```powershell
./driver/build.ps1
```

The script fetches the pinned upstream sample plus WIL, applies the original PowerMix modifications in a separate checkout, builds only the static endpoint library and kernel driver, stamps a separate PowerMix INF, and generates the catalog. A failure is not treated as a completed driver build. It does not install, sign, modify boot settings or change default audio devices. Build outputs are unsigned development files, not production-installable packages. The portable EXE does not install a driver.

## Signing and deployment gate

Do **not** install unsigned kernel code on a regular gaming PC or disable Secure Boot, memory integrity, or driver signature enforcement to test this project. Standard Windows kernel-mode loading requires appropriate signing. A developer test-signed package and isolated test VM/PC would be appropriate for a future validation stage; a Microsoft-signed production package is needed for normal gaming machines. See [Microsoft test signing documentation](https://learn.microsoft.com/windows-hardware/drivers/install/how-to-test-sign-a-driver-package). No automatic installer is included in 0.3.0. A reboot may be required for future driver installation, but not for the portable voice mode.

Before installation on real PCs: validate in an isolated VM with Driver Verifier and audio endpoint enumeration, stream open/close and underrun tests, multiple-app and sleep/resume tests, driver signing and removal workflow. Once signed and successfully installed, use Option 1 to check endpoint names and Option 15 to test local routes. Keep the internal Mic Feed out of game/default routing. If endpoint labels are ambiguous, do not run routing until corrected.

## Known limitations / verification

The FIFO logic is portable-testable; the source transformation is checked against the pinned Microsoft source. A successful WDK compile would not prove PnP installation, endpoint mapping, PCM delivery, safety under Driver Verifier, CS2 compatibility or the latency achieved by the LAN engine. Those require the driver test machine. The first-party driver is deliberately isolated from the existing LAN mode in this release.
