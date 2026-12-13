#pragma once
#include "common.h"

#include "hwinfo.h"

#include <pdh.h>
#include <psapi.h>

#include <algorithm>
#include <map>
#include <unordered_map>

namespace tw {

constexpr int kHistory = 60;

struct Series {
    std::vector<double> v = std::vector<double>(kHistory, 0.0);
    int filled = 0;
    void push(double x) {
        v.erase(v.begin());
        v.push_back(x);
        filled = std::min(filled + 1, kHistory);
    }
    double last() const { return v.back(); }
    double peak() const { return *std::max_element(v.end() - std::max(filled, 1), v.end()); }
};

struct ProcInfo {
    DWORD pid = 0, ppid = 0, threads = 0, handles = 0, session = 0, priority = 0;
    std::wstring name, path, user;
    double cpu = 0, io = 0, gpu = 0;
    double netRecv = 0, netSent = 0;  // bytes/s, from the network trace (0 when it isn't running)
    SIZE_T memory = 0;
    ULONGLONG created = 0;
    bool accessible = false, efficiency = false;
};

// One disk, network adapter or GPU. Disks: s1 read B/s, s2 write B/s, s3 active %, v4 response ms.
// Adapters: s1 receive B/s, s2 send B/s, v4 link bits/s. GPUs: s1 utilization %, s2 dedicated bytes,
// s3 shared bytes, v4 dedicated total bytes.
struct Device {
    std::wstring key, label, detail;
    int number = -1;
    Series s1, s2, s3;
    double v1 = 0, v2 = 0, v3 = 0, v4 = 0;
    double celsius = 0, fanRpm = 0, powerPercent = 0;  // 0 when the device doesn't report them
};

// One temperature reading with its history. `warning`/`critical` are the device's own limits when it reports them.
struct TempSensor {
    std::wstring key, name, kind;
    double celsius = 0, warning = 0, critical = 0, minSeen = 0, maxSeen = 0;
    Series history;
};

struct SystemStats {
    double cpu = 0, cpuMHz = 0, cpuPerformance = 0, kernel = 0;
    std::vector<double> cores, coreMHz;
    std::vector<std::pair<std::wstring, double>> temperaturesC;
    MEMORYSTATUSEX mem{};
    PERFORMANCE_INFORMATION perf{};
    double diskRead = 0, diskWrite = 0, netRecv = 0, netSent = 0;
    // CPU power from Windows' "Energy Meter" counters (the processor's own energy sensors), in watts.
    // hasCpuPower is false where Windows doesn't expose them; the per-core list is by physical core.
    bool hasCpuPower = false;
    double cpuPowerW = 0, coresPowerW = 0, cpuPowerPeakW = 0, cpuEnergyWh = 0;
    std::vector<double> corePowerW;
    ULONGLONG uptimeMs = 0;
    DWORD threads = 0;
};

class Sampler {
public:
    void Init();
    void Sample();
    void Shutdown();
    const std::vector<ProcInfo>& Processes() const { return procs_; }
    const SystemStats& Stats() const { return stats_; }
    const ProcInfo* Find(DWORD pid) const;
    DWORD LogicalProcessors() const { return cpuCount_; }

    Series cpu, mem, diskRead, diskWrite, netRecv, netSent, cpuMHz, kernel, temperature, memUsedBytes, cpuPower;
    std::vector<Series> cores;
    std::vector<Device> disks, nets, gpus;
    std::vector<TempSensor> sensors;
    const Device* FindDevice(const std::vector<Device>& list, const std::wstring& key) const;
    double HottestCelsius() const;
    // Whether per-process network rates are available, and why not when they aren't.
    bool HasProcessNetwork() const;
    const std::wstring& ProcessNetworkError() const { return netError_; }

private:
    void SampleDevices();
    void SampleTemperatures();
    int diskTempCountdown_ = 0;
    std::map<int, DiskTemperature> diskTemps_;
    void UpdateDevices(std::vector<Device>& list, std::map<std::wstring, Device>& fresh);
    int adapterRefresh_ = 0;
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> adapterNames_;  // pdh name -> label, detail
    PDH_HCOUNTER cDiskReadEach_ = nullptr, cDiskWriteEach_ = nullptr, cDiskIdle_ = nullptr, cDiskLatency_ = nullptr;
    PDH_HCOUNTER cNetRecvEach_ = nullptr, cNetSentEach_ = nullptr, cNetBandwidth_ = nullptr;
    PDH_HCOUNTER cGpuEngine_ = nullptr, cGpuDedicated_ = nullptr, cGpuShared_ = nullptr;
    PDH_HCOUNTER cCorePerf_ = nullptr, cCoreFreq_ = nullptr, cThermal_ = nullptr, cEnergy_ = nullptr;
    ULONGLONG lastPowerTick_ = 0;
    void SamplePower();
    bool thermalTenths_ = false;
    std::unordered_map<DWORD, double> gpuByPid_;
    std::unordered_map<DWORD, std::pair<ULONGLONG, ULONGLONG>> prevNet_;  // pid -> bytes received, sent
    std::wstring netError_;

    struct Prev {
        ULONGLONG cpuTime = 0, ioBytes = 0, created = 0;
    };
    struct Ident {
        std::wstring user, path;
    };
    void SampleSystem();
    void SampleProcesses();

    std::unordered_map<DWORD, Prev> prev_;
    std::map<std::pair<DWORD, ULONGLONG>, Ident> idents_;
    ULONGLONG prevWall_ = 0;
    DWORD cpuCount_ = 1;
    bool haveBaseline_ = false;
    ULONGLONG prevIdle_ = 0, prevKernel_ = 0, prevUser_ = 0;
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER cTotal_ = nullptr, cCores_ = nullptr, cPerf_ = nullptr, cFreq_ = nullptr;
    PDH_HCOUNTER cDiskRead_ = nullptr, cDiskWrite_ = nullptr, cNetRecv_ = nullptr, cNetSent_ = nullptr;
    std::vector<ProcInfo> procs_;
    SystemStats stats_;
};

extern Sampler g_sampler;

// Process actions. Each re-checks the creation time so a reused PID is never touched.
DWORD TerminatePid(DWORD pid, ULONGLONG created);
DWORD SetPriorityPid(DWORD pid, ULONGLONG created, DWORD priorityClass);
DWORD SetEfficiencyPid(DWORD pid, ULONGLONG created, bool enable);
bool IsCriticalProcess(DWORD pid, const std::wstring& name);

// A window with everything about one process: parent, command line, file details and its signature.
void ShowProcessDetails(HWND owner, const ProcInfo& p);

}  // namespace tw
