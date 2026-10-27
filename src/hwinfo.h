#pragma once
#include "common.h"

namespace tw {

struct CpuInfo {
    std::wstring name;
    DWORD baseMHz = 0, sockets = 0, cores = 0, logical = 0;
    ULONGLONG l1 = 0, l2 = 0, l3 = 0;
    bool virtualization = false;
};
const CpuInfo& GetCpuInfo();

struct MemoryModule {
    std::wstring locator, manufacturer, part;
    ULONGLONG bytes = 0;
    DWORD speed = 0, configuredSpeed = 0;
};
struct Smbios {
    std::wstring biosVendor, biosVersion, biosDate, systemMaker, systemModel, boardMaker, boardModel;
    std::vector<MemoryModule> modules;  // populated slots only
    int slots = 0;
};
const Smbios& GetSmbios();

struct GpuAdapter {
    std::wstring name, luidKey;
    LUID luid{};
    ULONGLONG dedicated = 0, shared = 0;
};
const std::vector<GpuAdapter>& GetGpuAdapters();

// Live GPU sensors from the graphics kernel (what Windows Task Manager shows). False if the driver doesn't report.
struct GpuSensors {
    double celsius = 0, fanRpm = 0, powerPercent = 0;
};
bool QueryGpuSensors(const LUID& luid, GpuSensors& out);

// Drive temperature from the storage driver, with the drive's own warning/critical limits (0 when not reported).
struct DiskTemperature {
    double celsius = 0, warning = 0, critical = 0;
};
bool QueryDiskTemperature(int diskNumber, DiskTemperature& out);

struct DiskInfo {
    std::wstring model;
    ULONGLONG size = 0;
    bool ssd = false, known = false, exists = false;
};
DiskInfo GetDiskInfo(int diskNumber);

struct NetAdapter {
    std::wstring friendlyName, description, pdhName, mac, type;
    std::vector<std::wstring> ipv4, ipv6;
    ULONGLONG linkBps = 0;
    bool up = false;
};
std::vector<NetAdapter> GetNetAdapters();

struct OsInfo {
    std::wstring name, version, build, edition, computer, user, firmware, secureBoot;
};
OsInfo GetOsInfo();

std::wstring FormatIpv4(const void* inAddr);
std::wstring FormatIpv6(const void* in6Addr);
std::wstring FormatBits(double bitsPerSecond);
std::wstring FormatMHz(double mhz);

}  // namespace tw
