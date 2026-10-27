#pragma once
#include "common.h"

#include <unordered_map>

namespace tw {

// Per-process network bytes from the Microsoft-Windows-Kernel-Network event provider (the data Resource Monitor
// shows). This only observes Windows' own events; Taskwatch still opens no connections. Needs administrator rights.
struct NetBytes {
    ULONGLONG received = 0, sent = 0;
};

// Starts the private trace session; false (with a reason) when it can't run, e.g. without admin rights.
bool NetTraceStart(std::wstring& error);
void NetTraceStop();
bool NetTraceRunning();
// Running totals since the session started, keyed by process ID. Loopback traffic (127.0.0.1, ::1) is excluded.
std::unordered_map<DWORD, NetBytes> NetTraceTotals();

}  // namespace tw
