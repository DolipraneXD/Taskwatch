#pragma once
#include "common.h"

namespace tw {

// RGB lighting through the vendors' own SDKs: MSI Mystic Light (MSI Center's "MSI SDK") and Corsair iCUE.
// Taskwatch talks only to those local SDKs; nothing goes to the network and no driver is installed.
// Every SDK call runs on one background thread; the page reads RgbCurrent() when notified.

enum class RgbVendor { Msi, Corsair };

struct RgbZone {
    RgbVendor vendor = RgbVendor::Msi;
    std::wstring device;  // "MSI motherboard", "NAUTILUS LCD CAP"...
    std::wstring name;    // "JRAINBOW1"; for Corsair the whole device
    std::wstring key;     // stable id across rescans
    COLORREF color = 0;
    std::wstring style;                // SDK effect name, such as NoAnimation or Rainbow
    std::vector<std::wstring> styles;  // effects this zone supports
};

struct RgbVendorState {
    std::wstring status;    // one line for the page
    bool ready = false;     // the SDK answered and listed devices
    bool needsAdmin = false;
    bool missingLibrary = false;
};

struct RgbSnapshot {
    bool scanned = false;  // at least one scan finished
    bool busy = false;
    std::vector<RgbZone> zones;
    RgbVendorState msi, corsair;
    std::wstring message;  // result of the last action
    bool canRestore = false;
};

// Posts `msg` to `notify` whenever the snapshot changes. Scanning starts on the first call.
void RgbStart(HWND notify, UINT msg);
void RgbRescan();
// Sets `style` (empty: keep each zone's effect) and `color` on the zones whose keys are given.
void RgbApply(const std::vector<std::wstring>& keys, const std::wstring& style, COLORREF color);
// Puts back the effects and colors the zones had when Taskwatch first read them.
void RgbRestore();
RgbSnapshot RgbCurrent();
void RgbShutdown();

// Folder searched for vendor SDK libraries that are not installed with the vendor's app.
std::wstring RgbLibraryFolder();
// "Steady" for NoAnimation, "Double flashing" for Doubleflashing...
std::wstring RgbEffectName(const std::wstring& style);

}  // namespace tw
