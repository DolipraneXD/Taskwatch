#pragma once
#include "common.h"

namespace tw {

// Laptop batteries, read from Windows' battery class driver: charge, power draw, health (full-charge capacity
// against design capacity), cycle count and identity. Capacities are mWh unless `relative` (then they are %).
struct BatteryInfo {
    std::wstring name, manufacturer, serial, chemistry;
    ULONG designCapacity = 0, fullCapacity = 0, capacity = 0, voltage = 0;  // mWh, mV
    LONG rate = 0;          // mW: negative while discharging, positive while charging
    bool rateKnown = false;
    ULONG cycleCount = 0;   // 0 when the battery doesn't report it
    double celsius = 0;     // 0 when the battery doesn't report it
    bool relative = false;  // capacities are percentages, not mWh
};

struct BatteryState {
    bool present = false;
    std::vector<BatteryInfo> batteries;
    int percent = 0;
    bool onAc = false, charging = false, saver = false;
    long secondsLeft = -1;  // Windows' estimate while discharging; -1 when unknown
    double rateW = 0;       // total, negative while discharging
    ULONG design = 0, full = 0, capacity = 0;  // totals in mWh (0 when relative)
    double HealthPercent() const { return design ? 100.0 * full / design : 0; }
    // Time to empty (discharging) or to full (charging) from the measured rate; -1 when unknown.
    long SecondsToFullOrEmpty() const;
};

struct BatterySample {
    ULONGLONG time = 0;  // FILETIME (UTC)
    float percent = 0, rateW = 0;
    bool onAc = false;
};

// Starts a fake battery that drains to 12 % and then charges to full, for testing on PCs without one.
void SimulateBattery();
bool BatterySimulated();

// Re-reads the batteries; called after each sampler tick. Also records history and checks the charge alerts.
void UpdateBattery();
const BatteryState& CurrentBattery();
// Whether this PC has a battery at all (checked once at startup, or simulated).
bool HasBattery();
// Samples every 10 seconds; up to 7 days, kept in %LOCALAPPDATA%\Taskwatch\battery-history.tsv.
const std::vector<BatterySample>& BatteryHistory();

std::wstring ChemistryName(const std::wstring& code);
std::wstring HealthVerdict(double healthPercent);

}  // namespace tw
