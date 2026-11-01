#include "battery.h"

// initguid first so GUID_DEVCLASS_BATTERY is defined in this file.
#include <initguid.h>
#include <winioctl.h>  // CTL_CODE, which batclass.h's IOCTLs need
#include <batclass.h>
#include <devguid.h>
#include <setupapi.h>

#include <cmath>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "alerts.h"
#include "shell.h"

namespace tw {
namespace {

constexpr ULONGLONG kSampleMs = 10 * 1000;
constexpr ULONGLONG kKeepFt = 7ULL * 24 * 3600 * 10000000;  // 7 days in FILETIME units

BatteryState g_state;
std::vector<BatterySample> g_history;
bool g_simulated = false, g_checked = false, g_hasBattery = false, g_historyLoaded = false;
ULONGLONG g_simStart = 0, g_lastSample = 0;

std::vector<std::wstring> BatteryPaths() {
    std::vector<std::wstring> paths;
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_BATTERY, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return paths;
    SP_DEVICE_INTERFACE_DATA did{};
    did.cbSize = sizeof(did);
    for (DWORD i = 0; i < 8 && SetupDiEnumDeviceInterfaces(set, nullptr, &GUID_DEVCLASS_BATTERY, i, &did); ++i) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &did, nullptr, 0, &size, nullptr);
        std::vector<BYTE> buf(size);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (SetupDiGetDeviceInterfaceDetailW(set, &did, detail, size, nullptr, nullptr)) paths.push_back(detail->DevicePath);
    }
    SetupDiDestroyDeviceInfoList(set);
    return paths;
}

bool Query(HANDLE h, ULONG tag, BATTERY_QUERY_INFORMATION_LEVEL level, void* out, DWORD size) {
    BATTERY_QUERY_INFORMATION q{};
    q.BatteryTag = tag;
    q.InformationLevel = level;
    DWORD got = 0;
    return DeviceIoControl(h, IOCTL_BATTERY_QUERY_INFORMATION, &q, sizeof(q), out, size, &got, nullptr) != 0;
}

std::wstring QueryString(HANDLE h, ULONG tag, BATTERY_QUERY_INFORMATION_LEVEL level) {
    wchar_t buf[128] = L"";
    if (!Query(h, tag, level, buf, sizeof(buf) - sizeof(wchar_t))) return L"";
    return buf;
}

bool ReadOne(const std::wstring& path, BatteryInfo& b) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    ULONG wait = 0, tag = 0;
    DWORD got = 0;
    bool ok = DeviceIoControl(h, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait), &tag, sizeof(tag), &got, nullptr) && tag;
    if (ok) {
        BATTERY_INFORMATION bi{};
        if (Query(h, tag, BatteryInformation, &bi, sizeof(bi))) {
            b.relative = (bi.Capabilities & BATTERY_CAPACITY_RELATIVE) != 0;
            b.designCapacity = bi.DesignedCapacity;
            b.fullCapacity = bi.FullChargedCapacity;
            b.cycleCount = bi.CycleCount;
            char chem[5] = {};
            memcpy(chem, bi.Chemistry, 4);
            b.chemistry = std::wstring(chem, chem + strlen(chem));
        }
        b.name = QueryString(h, tag, BatteryDeviceName);
        b.manufacturer = QueryString(h, tag, BatteryManufactureName);
        b.serial = QueryString(h, tag, BatterySerialNumber);
        ULONG kelvinTenths = 0;
        if (Query(h, tag, BatteryTemperature, &kelvinTenths, sizeof(kelvinTenths)) && kelvinTenths > 2000)
            b.celsius = kelvinTenths / 10.0 - 273.15;
        BATTERY_WAIT_STATUS ws{};
        ws.BatteryTag = tag;
        BATTERY_STATUS st{};
        if (DeviceIoControl(h, IOCTL_BATTERY_QUERY_STATUS, &ws, sizeof(ws), &st, sizeof(st), &got, nullptr)) {
            b.capacity = st.Capacity == BATTERY_UNKNOWN_CAPACITY ? 0 : st.Capacity;
            b.voltage = st.Voltage == BATTERY_UNKNOWN_VOLTAGE ? 0 : st.Voltage;
            b.rateKnown = static_cast<ULONG>(st.Rate) != BATTERY_UNKNOWN_RATE && !b.relative;
            b.rate = b.rateKnown ? st.Rate : 0;
        }
    }
    CloseHandle(h);
    return ok;
}

// The fake battery: 24 % draining 0.5 %/s to 12 %, then charging 2 %/s to 100 %, then full on AC.
void ReadSimulated(BatteryState& s) {
    double t = (GetTickCount64() - g_simStart) / 1000.0;
    double pct;
    bool charging = false, ac = false;
    if (t < 24) {
        pct = 24 - t * 0.5;
    } else {
        pct = std::min(100.0, 12 + (t - 24) * 2);
        ac = true;
        charging = pct < 100;
    }
    BatteryInfo b;
    b.name = L"Simulated battery";
    b.manufacturer = L"Taskwatch";
    b.serial = L"SIM-0001";
    b.chemistry = L"LiP";
    b.designCapacity = 57000;
    b.fullCapacity = 49800;
    b.capacity = static_cast<ULONG>(b.fullCapacity * pct / 100.0);
    b.voltage = static_cast<ULONG>(11100 + 1500 * pct / 100.0);
    b.rateKnown = true;
    b.rate = charging ? 45000 : ac ? 0 : -12400;
    b.cycleCount = 214;
    b.celsius = charging ? 38.5 : 33.0;
    s.batteries = {b};
    s.percent = static_cast<int>(std::lround(pct));
    s.onAc = ac;
    s.charging = charging;
    s.saver = !ac && pct <= 20;
    s.secondsLeft = ac ? -1 : static_cast<long>(b.capacity / 12400.0 * 3600);
}

void LoadHistory() {
    g_historyLoaded = true;
    if (g_simulated) return;  // a simulated battery never touches the real history file
    std::ifstream in(std::filesystem::path(AppDataFile(L"battery-history.tsv")), std::ios::binary);
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG cutoff = ToU64(now) - kKeepFt;
    std::string line;
    while (std::getline(in, line)) {
        std::stringstream ss(line);
        BatterySample s;
        int ac = 0;
        if (ss >> s.time >> s.percent >> s.rateW >> ac && s.time >= cutoff) {
            s.onAc = ac != 0;
            g_history.push_back(s);
        }
    }
}

void Record(const BatteryState& s) {
    ULONGLONG now = GetTickCount64();
    if (g_lastSample && now - g_lastSample < (g_simulated ? 1000 : kSampleMs)) return;
    g_lastSample = now;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    BatterySample b{ToU64(ft), static_cast<float>(s.percent), static_cast<float>(s.rateW), s.onAc};
    g_history.push_back(b);
    while (!g_history.empty() && g_history.front().time + kKeepFt < b.time) g_history.erase(g_history.begin());
    if (g_simulated) return;
    std::ofstream o(std::filesystem::path(AppDataFile(L"battery-history.tsv")), std::ios::binary | std::ios::app);
    o << b.time << '\t' << b.percent << '\t' << b.rateW << '\t' << (b.onAc ? 1 : 0) << '\n';
}

// "Battery is low" while discharging, and "unplug to protect the battery" while charging. Each fires once,
// and re-arms when the battery moves well away from its limit (or the charger is plugged or unplugged).
void CheckAlerts(const BatteryState& s) {
    static bool lowFired = false, fullFired = false;
    if (!s.onAc && g_settings.batteryLowAlert && s.percent <= g_settings.batteryLowPercent && !lowFired) {
        lowFired = true;
        LogAlert(L"Battery low (" + std::to_wstring(g_settings.batteryLowPercent) + L" %)", L"Battery is low",
                 L"Battery at " + std::to_wstring(s.percent) + L" %. Plug in the charger soon.");
    }
    if (s.onAc || s.percent > g_settings.batteryLowPercent + 5) lowFired = false;
    if (s.onAc && g_settings.batteryFullAlert && s.percent >= g_settings.batteryFullPercent && !fullFired) {
        fullFired = true;
        LogAlert(L"Unplug reminder (" + std::to_wstring(g_settings.batteryFullPercent) + L" %)",
                 L"Battery charged to " + std::to_wstring(s.percent) + L" %",
                 L"Battery at " + std::to_wstring(s.percent) + L" %. You can unplug now; keeping it between 20 and "
                 L"80 % helps it last longer.");
    }
    if (!s.onAc || s.percent < g_settings.batteryFullPercent - 5) fullFired = false;
}

}  // namespace

long BatteryState::SecondsToFullOrEmpty() const {
    if (!rateW || !full) return -1;
    double wh = rateW > 0 ? (full - capacity) / 1000.0 : capacity / 1000.0;
    return static_cast<long>(wh / std::fabs(rateW) * 3600);
}

void SimulateBattery() {
    g_simulated = true;
    g_simStart = GetTickCount64();
}

bool BatterySimulated() { return g_simulated; }

bool HasBattery() {
    if (!g_checked) {
        g_checked = true;
        g_hasBattery = g_simulated || !BatteryPaths().empty();
    }
    return g_hasBattery;
}

void UpdateBattery() {
    if (!HasBattery()) return;
    if (!g_historyLoaded) LoadHistory();
    BatteryState s;
    s.present = true;
    if (g_simulated) {
        ReadSimulated(s);
    } else {
        static std::vector<std::wstring> paths;
        static ULONGLONG pathsAt = 0;
        if (!pathsAt || GetTickCount64() - pathsAt > 60 * 1000) {
            paths = BatteryPaths();
            pathsAt = GetTickCount64();
        }
        for (const auto& path : paths) {
            BatteryInfo b;
            if (ReadOne(path, b)) s.batteries.push_back(b);
        }
        SYSTEM_POWER_STATUS ps{};
        GetSystemPowerStatus(&ps);
        s.percent = ps.BatteryLifePercent <= 100 ? ps.BatteryLifePercent : 0;
        s.onAc = ps.ACLineStatus == 1;
        s.charging = (ps.BatteryFlag & 8) != 0;
        s.saver = ps.SystemStatusFlag != 0;
        s.secondsLeft = ps.BatteryLifeTime == static_cast<DWORD>(-1) ? -1 : static_cast<long>(ps.BatteryLifeTime);
    }
    bool relative = false;
    for (const auto& b : s.batteries) {
        relative |= b.relative;
        s.rateW += b.rate / 1000.0;
        s.design += b.designCapacity;
        s.full += b.fullCapacity;
        s.capacity += b.capacity;
    }
    if (relative) s.design = s.full = s.capacity = 0;
    if (!s.charging && s.rateW > 0) s.charging = true;
    g_state = s;
    Record(s);
    CheckAlerts(s);
}

const BatteryState& CurrentBattery() { return g_state; }

const std::vector<BatterySample>& BatteryHistory() {
    if (!g_historyLoaded) LoadHistory();
    return g_history;
}

std::wstring ChemistryName(const std::wstring& code) {
    std::wstring c = Lower(code);
    if (c == L"lion" || c == L"li-i" || c == L"li") return L"Lithium-ion";
    if (c == L"lip" || c == L"lipo") return L"Lithium polymer";
    if (c == L"nimh") return L"Nickel metal hydride";
    if (c == L"nicd") return L"Nickel cadmium";
    if (c == L"pbac") return L"Lead acid";
    if (c == L"ram") return L"Rechargeable alkaline";
    return code.empty() ? L"—" : code;
}

std::wstring HealthVerdict(double health) {
    if (health <= 0) return L"Not reported";
    if (health >= 90) return L"Excellent";
    if (health >= 80) return L"Good";
    if (health >= 60) return L"Worn: holds noticeably less than when new";
    return L"Very worn: consider replacing the battery";
}

}  // namespace tw
