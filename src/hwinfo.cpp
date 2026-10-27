#include "hwinfo.h"

#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <dxgi.h>
#include <winioctl.h>

#include <cwchar>
#include <map>

namespace tw {

namespace {

std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[512];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return L"";
    std::wstring s = buf;
    size_t a = s.find_first_not_of(L' '), b = s.find_last_not_of(L' ');
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

DWORD RegDword(HKEY root, const wchar_t* key, const wchar_t* value, DWORD fallback = 0) {
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS) return fallback;
    return v;
}

std::wstring Widen(const char* s, size_t maxLen) {
    std::string narrow(s, strnlen(s, maxLen));
    size_t a = narrow.find_first_not_of(' '), b = narrow.find_last_not_of(' ');
    narrow = a == std::string::npos ? "" : narrow.substr(a, b - a + 1);
    int n = MultiByteToWideChar(CP_UTF8, 0, narrow.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, narrow.c_str(), -1, w.data(), n);
    return w;
}

}  // namespace

const CpuInfo& GetCpuInfo() {
    static CpuInfo info;
    static bool loaded = false;
    if (loaded) return info;
    loaded = true;
    const wchar_t* key = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    info.name = RegString(HKEY_LOCAL_MACHINE, key, L"ProcessorNameString");
    info.baseMHz = RegDword(HKEY_LOCAL_MACHINE, key, L"~MHz");
    info.virtualization = IsProcessorFeaturePresent(PF_VIRT_FIRMWARE_ENABLED);

    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &len);
    std::vector<BYTE> buf(len);
    if (len && GetLogicalProcessorInformationEx(RelationAll,
                                                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
                                                &len)) {
        for (DWORD off = 0; off < len;) {
            auto* p = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
            if (p->Relationship == RelationProcessorCore) {
                ++info.cores;
                for (WORD g = 0; g < p->Processor.GroupCount; ++g)
                    info.logical += static_cast<DWORD>(__builtin_popcountll(p->Processor.GroupMask[g].Mask));
            } else if (p->Relationship == RelationProcessorPackage) {
                ++info.sockets;
            } else if (p->Relationship == RelationCache) {
                if (p->Cache.Level == 1) info.l1 += p->Cache.CacheSize;
                if (p->Cache.Level == 2) info.l2 += p->Cache.CacheSize;
                if (p->Cache.Level == 3) info.l3 += p->Cache.CacheSize;
            }
            off += p->Size;
        }
    }
    return info;
}

const Smbios& GetSmbios() {
    static Smbios info;
    static bool loaded = false;
    if (loaded) return info;
    loaded = true;
    constexpr DWORD kRsmb = 'R' << 24 | 'S' << 16 | 'M' << 8 | 'B';
    UINT size = GetSystemFirmwareTable(kRsmb, 0, nullptr, 0);
    if (!size) return info;
    std::vector<BYTE> raw(size);
    if (GetSystemFirmwareTable(kRsmb, 0, raw.data(), size) != size || size < 8) return info;
    DWORD tableLen = *reinterpret_cast<DWORD*>(raw.data() + 4);
    const BYTE* p = raw.data() + 8;
    const BYTE* end = p + std::min<size_t>(tableLen, size - 8);

    while (p + 4 <= end) {
        BYTE type = p[0], len = p[1];
        if (len < 4 || p + len > end) break;
        // Strings follow the formatted area, each NUL-terminated, the set ending in a double NUL.
        std::vector<std::wstring> strings;
        const BYTE* s = p + len;
        while (s < end && *s) {
            const char* str = reinterpret_cast<const char*>(s);
            size_t n = strnlen(str, static_cast<size_t>(end - s));
            strings.push_back(Widen(str, n));
            s += n + 1;
        }
        const BYTE* next = s + 1;
        if (s == p + len) next = s + 2;
        auto str = [&](size_t offset) -> std::wstring {
            if (offset >= len) return L"";
            BYTE idx = p[offset];
            return idx && idx <= strings.size() ? strings[idx - 1] : L"";
        };
        auto word = [&](size_t offset) -> WORD {
            return offset + 1 < len ? static_cast<WORD>(p[offset] | (p[offset + 1] << 8)) : 0;
        };
        if (type == 0) {
            info.biosVendor = str(0x04);
            info.biosVersion = str(0x05);
            info.biosDate = str(0x08);
        } else if (type == 1) {
            info.systemMaker = str(0x04);
            info.systemModel = str(0x05);
        } else if (type == 2) {
            info.boardMaker = str(0x04);
            info.boardModel = str(0x05);
        } else if (type == 17) {
            ++info.slots;
            WORD sz = word(0x0C);
            ULONGLONG bytes = 0;
            if (sz == 0x7FFF && len >= 0x20)
                bytes = static_cast<ULONGLONG>(*reinterpret_cast<const DWORD*>(p + 0x1C)) << 20;
            else if (sz != 0 && sz != 0xFFFF)
                bytes = (sz & 0x8000) ? static_cast<ULONGLONG>(sz & 0x7FFF) << 10 : static_cast<ULONGLONG>(sz) << 20;
            if (bytes) {
                MemoryModule m;
                m.bytes = bytes;
                m.locator = str(0x10);
                m.speed = word(0x15);
                m.manufacturer = str(0x17);
                m.part = str(0x1A);
                m.configuredSpeed = word(0x20);
                info.modules.push_back(std::move(m));
            }
        } else if (type == 127) {
            break;
        }
        p = next;
    }
    return info;
}

const std::vector<GpuAdapter>& GetGpuAdapters() {
    static std::vector<GpuAdapter> list;
    static bool loaded = false;
    if (loaded) return list;
    loaded = true;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return list;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(adapter->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            wchar_t key[64];
            swprintf(key, 64, L"luid_0x%08lX_0x%08lX", static_cast<unsigned long>(d.AdapterLuid.HighPart),
                     static_cast<unsigned long>(d.AdapterLuid.LowPart));
            bool dup = false;
            for (const auto& g : list) dup |= g.luidKey == key;
            if (!dup) list.push_back({d.Description, key, d.AdapterLuid, d.DedicatedVideoMemory, d.SharedSystemMemory});
        }
        adapter->Release();
    }
    factory->Release();
    return list;
}

DiskInfo GetDiskInfo(int diskNumber) {
    static std::map<int, DiskInfo> cache;
    auto it = cache.find(diskNumber);
    if (it != cache.end()) return it->second;
    DiskInfo info;
    std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(diskNumber);
    HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        info.exists = true;
        STORAGE_PROPERTY_QUERY q{};
        q.PropertyId = StorageDeviceProperty;
        q.QueryType = PropertyStandardQuery;
        BYTE out[1024]{};
        DWORD got = 0;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), out, sizeof(out), &got, nullptr)) {
            auto* d = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(out);
            std::wstring vendor, product;
            if (d->VendorIdOffset && d->VendorIdOffset < got)
                vendor = Widen(reinterpret_cast<char*>(out + d->VendorIdOffset), got - d->VendorIdOffset);
            if (d->ProductIdOffset && d->ProductIdOffset < got)
                product = Widen(reinterpret_cast<char*>(out + d->ProductIdOffset), got - d->ProductIdOffset);
            info.model = vendor.empty() ? product : vendor + L" " + product;
        }
        q.PropertyId = StorageDeviceSeekPenaltyProperty;
        DEVICE_SEEK_PENALTY_DESCRIPTOR seek{};
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &seek, sizeof(seek), &got, nullptr)) {
            info.known = true;
            info.ssd = !seek.IncursSeekPenalty;
        }
        CloseHandle(h);
    }
    h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                    nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        GET_LENGTH_INFORMATION len{};
        DWORD got = 0;
        if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &len, sizeof(len), &got, nullptr))
            info.size = static_cast<ULONGLONG>(len.Length.QuadPart);
        CloseHandle(h);
    }
    cache[diskNumber] = info;
    return info;
}

namespace {
// D3DKMT structures as declared in d3dkmthk.h (Windows 10 1803+); the functions live in gdi32.dll.
using D3dkmtHandle = UINT;
struct OpenAdapterFromLuid {
    LUID luid;
    D3dkmtHandle adapter;
};
struct QueryAdapterInfo {
    D3dkmtHandle adapter;
    int type;
    void* data;
    UINT size;
};
struct CloseAdapterArgs {
    D3dkmtHandle adapter;
};
struct AdapterPerfData {
    UINT32 physicalAdapterIndex;
    ULONGLONG memoryFrequency, maxMemoryFrequency, maxMemoryFrequencyOC, memoryBandwidth, pcieBandwidth;
    ULONG fanRpm, power, temperature;  // power in tenths of a percent of the board limit, temperature in deci-°C
    UCHAR powerStateOverride;
};
constexpr int kQueryAdapterPerfData = 62;  // KMTQAITYPE_ADAPTERPERFDATA

template <class F>
F Gdi(const char* name) {
    return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"gdi32.dll"), name)));
}
}  // namespace

bool QueryGpuSensors(const LUID& luid, GpuSensors& out) {
    static auto open = Gdi<LONG(WINAPI*)(OpenAdapterFromLuid*)>("D3DKMTOpenAdapterFromLuid");
    static auto query = Gdi<LONG(WINAPI*)(QueryAdapterInfo*)>("D3DKMTQueryAdapterInfo");
    static auto close = Gdi<LONG(WINAPI*)(CloseAdapterArgs*)>("D3DKMTCloseAdapter");
    if (!open || !query || !close) return false;
    OpenAdapterFromLuid o{luid, 0};
    if (open(&o) != 0) return false;
    AdapterPerfData perf{};
    QueryAdapterInfo q{o.adapter, kQueryAdapterPerfData, &perf, sizeof(perf)};
    bool ok = query(&q) == 0 && perf.temperature > 0;
    CloseAdapterArgs c{o.adapter};
    close(&c);
    if (!ok) return false;
    out.celsius = perf.temperature / 10.0;
    out.fanRpm = perf.fanRpm;
    out.powerPercent = perf.power / 10.0;
    return true;
}

bool QueryDiskTemperature(int diskNumber, DiskTemperature& out) {
    std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(diskNumber);
    HANDLE h = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = StorageDeviceTemperatureProperty;
    q.QueryType = PropertyStandardQuery;
    BYTE buf[512]{};
    DWORD got = 0;
    bool ok = DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), buf, sizeof(buf), &got, nullptr) &&
              got >= sizeof(STORAGE_TEMPERATURE_DATA_DESCRIPTOR);
    CloseHandle(h);
    if (!ok) return false;
    auto* t = reinterpret_cast<STORAGE_TEMPERATURE_DATA_DESCRIPTOR*>(buf);
    if (t->InfoCount == 0) return false;
    // Drives can report several sensors (an NVMe controller and its flash); the hottest is what matters.
    double hottest = -1000;
    for (USHORT i = 0; i < t->InfoCount && sizeof(STORAGE_TEMPERATURE_DATA_DESCRIPTOR) + i * sizeof(STORAGE_TEMPERATURE_INFO) <= got; ++i)
        hottest = std::max(hottest, static_cast<double>(t->TemperatureInfo[i].Temperature));
    if (hottest <= -273) return false;
    out.celsius = hottest;
    out.warning = t->WarningTemperature > 0 ? t->WarningTemperature : 0;
    out.critical = t->CriticalTemperature > 0 ? t->CriticalTemperature : 0;
    return true;
}

std::wstring FormatIpv4(const void* inAddr) {
    using Fn = PWSTR(NTAPI*)(const void*, PWSTR);
    static Fn fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlIpv4AddressToStringW")));
    wchar_t buf[32] = L"";
    if (fn) fn(inAddr, buf);
    return buf;
}

std::wstring FormatIpv6(const void* in6Addr) {
    using Fn = PWSTR(NTAPI*)(const void*, PWSTR);
    static Fn fn = reinterpret_cast<Fn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlIpv6AddressToStringW")));
    wchar_t buf[64] = L"";
    if (fn) fn(in6Addr, buf);
    return buf;
}

std::vector<NetAdapter> GetNetAdapters() {
    std::vector<NetAdapter> list;
    ULONG size = 32 * 1024;
    std::vector<BYTE> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && rc == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_UNSPEC,
                                  GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                  reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc != NO_ERROR) return list;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        NetAdapter n;
        n.friendlyName = a->FriendlyName ? a->FriendlyName : L"";
        n.description = a->Description ? a->Description : L"";
        n.pdhName = n.description;
        for (auto& c : n.pdhName) {
            if (c == L'(') c = L'[';
            else if (c == L')') c = L']';
            else if (c == L'#' || c == L'/' || c == L'\\') c = L'_';
        }
        wchar_t mac[64] = L"";
        for (ULONG i = 0; i < a->PhysicalAddressLength && i < 8; ++i)
            swprintf(mac + wcslen(mac), 8, i ? L"-%02X" : L"%02X", a->PhysicalAddress[i]);
        n.mac = mac;
        n.type = a->IfType == IF_TYPE_ETHERNET_CSMACD ? L"Ethernet"
                 : a->IfType == IF_TYPE_IEEE80211     ? L"Wi-Fi"
                                                      : L"Other";
        n.up = a->OperStatus == IfOperStatusUp;
        n.linkBps = std::max(a->TransmitLinkSpeed, a->ReceiveLinkSpeed);
        if (n.linkBps == static_cast<ULONG64>(-1)) n.linkBps = 0;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            const sockaddr* sa = u->Address.lpSockaddr;
            if (sa->sa_family == AF_INET)
                n.ipv4.push_back(FormatIpv4(&reinterpret_cast<const sockaddr_in*>(sa)->sin_addr));
            else if (sa->sa_family == AF_INET6)
                n.ipv6.push_back(FormatIpv6(&reinterpret_cast<const sockaddr_in6*>(sa)->sin6_addr));
        }
        list.push_back(std::move(n));
    }
    return list;
}

OsInfo GetOsInfo() {
    OsInfo o;
    const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    o.name = RegString(HKEY_LOCAL_MACHINE, key, L"ProductName");
    std::wstring build = RegString(HKEY_LOCAL_MACHINE, key, L"CurrentBuild");
    DWORD ubr = RegDword(HKEY_LOCAL_MACHINE, key, L"UBR");
    // Windows 11 still reports "Windows 10" in ProductName; the build number tells them apart.
    if (_wtoi(build.c_str()) >= 22000 && o.name.rfind(L"Windows 10", 0) == 0) o.name.replace(8, 2, L"11");
    o.version = RegString(HKEY_LOCAL_MACHINE, key, L"DisplayVersion");
    o.build = build + (ubr ? L"." + std::to_wstring(ubr) : L"");
    o.edition = RegString(HKEY_LOCAL_MACHINE, key, L"EditionID");
    wchar_t buf[256];
    DWORD n = 256;
    if (GetComputerNameExW(ComputerNameDnsHostname, buf, &n)) o.computer = buf;
    n = 256;
    if (GetUserNameW(buf, &n)) o.user = buf;
    FIRMWARE_TYPE fw = FirmwareTypeUnknown;
    if (GetFirmwareType(&fw)) o.firmware = fw == FirmwareTypeUefi ? L"UEFI" : fw == FirmwareTypeBios ? L"Legacy BIOS" : L"Unknown";
    DWORD sb = RegDword(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\SecureBoot\\State",
                        L"UEFISecureBootEnabled", 2);
    o.secureBoot = sb == 1 ? L"On" : sb == 0 ? L"Off" : L"Not supported";
    return o;
}

std::wstring FormatBits(double bps) {
    static const wchar_t* units[] = {L"bps", L"Kbps", L"Mbps", L"Gbps", L"Tbps"};
    int u = 0;
    while (bps >= 1000.0 && u < 4) {
        bps /= 1000.0;
        ++u;
    }
    wchar_t buf[48];
    swprintf(buf, 48, u == 0 ? L"%.0f %ls" : L"%.1f %ls", bps, units[u]);
    return buf;
}

std::wstring FormatMHz(double mhz) {
    wchar_t buf[32];
    if (mhz >= 1000)
        swprintf(buf, 32, L"%.2f GHz", mhz / 1000.0);
    else
        swprintf(buf, 32, L"%.0f MHz", mhz);
    return buf;
}

}  // namespace tw
