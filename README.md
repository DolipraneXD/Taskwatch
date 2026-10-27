# Taskwatch

An offline task manager for Windows, written in Win32 C++20.

Pages: Summary, Performance, Processes, System Info, App history, Startup, Users, Services,
Power & Freq, Temperatures, Sensors, Benchmarks, Flight Recorder and Connections. It also has
skins, video recording of the window, and per-app download/upload speed via Windows event tracing.

Taskwatch never opens network connections and installs no drivers.

## Build

Needs GCC (MinGW-w64, e.g. WinLibs) with `g++` and `windres` on PATH.

```powershell
.\build.ps1
```

The executable is written to `build\Taskwatch.exe`. Run it as administrator for per-app
network usage and full process details.
