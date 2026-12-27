# Taskwatch

[![Build](https://github.com/DolipraneXD/Taskwatch/actions/workflows/build.yml/badge.svg)](https://github.com/DolipraneXD/Taskwatch/actions/workflows/build.yml)

An offline task manager for Windows, written in Win32 C++20.

Pages: Summary, Performance, Processes, System Info, App history, Startup, Users, Services,
Power & Freq, Temperatures, Sensors, Benchmarks, Flight Recorder, Connections, Alerts and
Crashes & events. It also has
skins, video recording of the window, and per-app download/upload speed via Windows event tracing.

- **Process trust check:** every process shows who signed its file (Microsoft, another publisher,
  unsigned, or a signature that doesn't check out). Double-click a process for its details:
  parent, command line, file version and signature.
- **Alerts:** rules such as "CPU above 90 % for 30 s" or "an app uploading more than 5 MB/s for a
  minute" show a Windows notification and are kept in a history.
- **Crashes & events:** app crashes and hangs, blue screens, unexpected shutdowns, service crashes,
  display driver resets, hardware (WHEA) and disk errors, read from Windows' own event logs, with
  the full Windows text for each and a "Save report" text file to share when asking for help.
- **Battery (laptops):** charge, power draw, time left or time to full, battery health and wear
  (full-charge vs design capacity), cycle count, a charge history (1 hour, 24 hours, 7 days),
  low-battery and "unplug at 80 %" notifications, and Windows' own battery report. The page only
  appears on PCs with a battery; start Taskwatch with `--simulate-battery` to try it on a desktop.

Taskwatch never opens network connections and installs no drivers. Signature checks use only
the certificates already on the PC (no revocation lookups).

## Build

Needs GCC (MinGW-w64, e.g. WinLibs) with `g++` and `windres` on PATH.

```powershell
.\build.ps1
```

The executable is written to `build\Taskwatch.exe`. Run it as administrator for per-app
network usage and full process details.

Every push is built by GitHub Actions; the `Taskwatch` artifact on each run is the exe. Pushing a
tag such as `v1.4.0` also publishes it as a release.

## Linux version

The `linux/` folder holds a separate version for Linux, written with Qt 6. It has the same pages, except
App history and Lighting. It needs GCC 13 or later, CMake, Ninja and Qt 6.4 or later (base and SVG).

```bash
cmake -S linux -B build/linux -G Ninja
cmake --build build/linux
ctest --test-dir build/linux -j4
cmake --install build/linux --prefix ~/.local
```

Differences from Windows:

- Services uses systemd, Users uses logind, and Crashes & events uses the systemd journal. The system asks
  for your password when a change needs it.
- Startup shows autostart programs and your own systemd services. A change applies to your account only.
- Per-app network speed, the "signed by" check, window recording and the updater are Windows only.
- Most systems let only root read the CPU's power. To let every user read it until the next restart:

  ```bash
  sudo chmod a+r /sys/class/powercap/intel-rapl:*/energy_uj
  ```

  Linux closed this to normal users because precise power readings can leak secrets from other programs
  (CVE-2020-8694), so do this only on a PC you don't share.

## Installer and updates

```powershell
.\installer\build-installer.ps1   # needs Inno Setup 6: winget install JRSoftware.InnoSetup
```

writes `build\installer\TaskwatchSetup-<version>.exe` (installs into Program Files) and `SHA256SUMS.txt`.

Installers are published to the public
[Taskwatch-releases](https://github.com/DolipraneXD/Taskwatch-releases) repository, which Taskwatch's updater
reads (Help > Check for updates, or the optional weekly check). That's the only network access Taskwatch has.

To release a version: bump `src/version.h`, then either

- run `.\installer\publish-release.ps1 -Version 1.6.0 -NotesFile notes.md` (uses your `gh` login), or
- push an annotated tag (`git tag -a v1.6.0 -m "notes"`); CI builds it and, once the `RELEASES_TOKEN` secret
  holds a fine-grained token with Contents read/write on Taskwatch-releases, publishes it there too.
