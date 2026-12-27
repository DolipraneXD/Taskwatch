#pragma once
#include <QString>

#include <algorithm>
#include <optional>
#include <vector>

namespace tw {

constexpr int kHistory = 60;

// The last 60 samples of one value.
struct Series {
    std::vector<double> v = std::vector<double>(kHistory, 0.0);
    int filled = 0;
    // Drops the oldest value, so the length never changes.
    void push(double x) {
        v.erase(v.begin());
        v.push_back(x);
        filled = std::min(filled + 1, kHistory);
    }
    double last() const { return v.back(); }
    double peak() const { return *std::max_element(v.end() - std::max(filled, 1), v.end()); }
};

// One process. Values the kernel only shows to the process's owner are empty for other users' processes.
struct ProcInfo {
    int pid = 0, ppid = 0, threads = 0, nice = 0;
    uint uid = 0;
    char state = '?';
    QString name, path, command, user;
    double cpu = 0, gpu = 0;
    std::optional<double> io;
    std::optional<int> handles;
    double memory = 0;
    // Clock ticks after boot; with the pid this identifies the process.
    quint64 started = 0;
    bool kernelThread = false;
};

// One disk, network adapter or GPU. Disks: s1 read B/s, s2 write B/s, s3 active %, v4 response ms.
// Adapters: s1 receive B/s, s2 send B/s, v4 link bits/s. GPUs: s1 utilization %, s2 dedicated bytes,
// v4 dedicated total bytes. v1..v3 are the latest s1..s3.
struct Device {
    QString key, label, detail;
    Series s1, s2, s3;
    double v1 = 0, v2 = 0, v3 = 0, v4 = 0;
    double celsius = 0, fanRpm = 0, powerW = 0;
    // A sleeping GPU is left alone, because asking for its sensors would wake it.
    bool asleep = false, hasLoad = true;
};

// One temperature with its history. The limits are the device's own, 0 when it doesn't report them.
struct TempSensor {
    QString key, name, kind;
    double celsius = 0, warning = 0, critical = 0, minSeen = 0, maxSeen = 0;
    Series history;
};

struct MemInfo {
    double total = 0, available = 0, free = 0, buffers = 0, cached = 0, slab = 0, dirty = 0;
    double swapTotal = 0, swapFree = 0, committed = 0, commitLimit = 0;
    double used() const { return total - available; }
    double percent() const { return total > 0 ? used() / total * 100.0 : 0; }
};

struct SystemStats {
    double cpu = 0, kernel = 0, cpuMHz = 0;
    std::vector<double> cores, coreMHz;
    MemInfo mem;
    double diskRead = 0, diskWrite = 0, netRecv = 0, netSent = 0;
    // CPU package power from RAPL. Most systems let only root read it; cpuPowerDenied says that is the reason.
    bool hasCpuPower = false, cpuPowerDenied = false;
    double cpuPowerW = 0, coresPowerW = 0, cpuPowerPeakW = 0, cpuEnergyWh = 0;
    quint64 uptimeMs = 0;
    int threads = 0, processes = 0;
};

}  // namespace tw
