#pragma once
#include "common.h"

namespace tw {

// Crashes and other trouble Windows has already logged in its own event logs (Application and System).
// Read-only and local: nothing is sent anywhere.
enum class EventKind { AppCrash, AppHang, BlueScreen, Shutdown, ServiceCrash, DriverReset, Hardware, Disk, Count };

struct SystemEvent {
    ULONGLONG time = 0;  // FILETIME (UTC)
    EventKind kind = EventKind::AppCrash;
    std::wstring source;   // the app, service, driver or component involved
    std::wstring summary;  // one line for the list
    std::wstring message;  // Windows' full text for the event
    std::wstring meaning;  // what it means in plain words, and what usually helps
    std::wstring module;   // app crashes: the file the crash happened in
    unsigned long code = 0;  // app crashes: exception code; blue screens: bug check code
    std::wstring provider;
    DWORD id = 0;
};

const wchar_t* EventKindName(EventKind k, bool plural = false);
COLORREF EventKindColor(EventKind k);

// Events from the last `days` days (0 for everything the logs still hold), newest first.
// Fills `error` when a log can't be read. Takes up to a few seconds on a large log, so call it off the UI thread.
std::vector<SystemEvent> ReadSystemEvents(int days, std::wstring& error);

// A plain-text report: the PC, a summary by type, the apps that crash most, then every event in full.
std::wstring FormatEventReport(const std::vector<SystemEvent>& events, const std::wstring& range);

std::wstring EventLocalTime(ULONGLONG ft);

}  // namespace tw
