#pragma once
#include "common.h"

namespace tw {

// Per-app totals from Windows' System Resource Usage Monitor database (SRUDB.dat).
struct AppUsage {
    std::wstring name, id;
    ULONGLONG cycles = 0, bytesRead = 0, bytesWritten = 0, netSent = 0, netReceived = 0;
    double lastUsed = 0;  // OLE automation date
};

struct SrumResult {
    std::vector<AppUsage> apps;
    double oldest = 0, newest = 0;
    std::wstring error;
};

// Copies the live database through a shadow copy and reads it. Requires administrator rights.
SrumResult ReadSrum(int days);

std::wstring FormatOleDate(double ole);

}  // namespace tw
