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
