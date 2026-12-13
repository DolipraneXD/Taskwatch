#include "sampler.h"

#include "hwinfo.h"
#include "net_etw.h"

#include <pdhmsg.h>
#include <tlhelp32.h>

#include <cwchar>

namespace tw {

Sampler g_sampler;

namespace {

// GetProcessInformation/SetProcessInformation are resolved at runtime so older headers and OS builds still work.
using ProcInfoFn = BOOL(WINAPI*)(HANDLE, int, LPVOID, DWORD);
ProcInfoFn g_getProcessInformation = nullptr;
ProcInfoFn g_setProcessInformation = nullptr;
constexpr int kProcessPowerThrottling = 4;
constexpr ULONG kThrottleVersion = 1;
constexpr ULONG kThrottleExecutionSpeed = 1;
struct PowerThrottling {
    ULONG version, controlMask, stateMask;
};

void LoadKernelFunctions() {
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    g_getProcessInformation =
        reinterpret_cast<ProcInfoFn>(reinterpret_cast<void*>(GetProcAddress(k32, "GetProcessInformation")));
    g_setProcessInformation =
        reinterpret_cast<ProcInfoFn>(reinterpret_cast<void*>(GetProcAddress(k32, "SetProcessInformation")));
}

bool QueryEfficiency(HANDLE h) {
    if (!g_getProcessInformation) return false;
    PowerThrottling s{kThrottleVersion, 0, 0};
    if (!g_getProcessInformation(h, kProcessPowerThrottling, &s, sizeof(s))) return false;
    return (s.controlMask & kThrottleExecutionSpeed) && (s.stateMask & kThrottleExecutionSpeed);
}

bool CounterValue(PDH_HCOUNTER c, double& out) {
    if (!c) return false;
    PDH_FMT_COUNTERVALUE v{};
    if (PdhGetFormattedCounterValue(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) != ERROR_SUCCESS) return false;
    if (v.CStatus != PDH_CSTATUS_VALID_DATA && v.CStatus != PDH_CSTATUS_NEW_DATA) return false;
    out = v.doubleValue;
    return true;
}

std::vector<std::pair<std::wstring, double>> CounterArray(PDH_HCOUNTER c) {
    std::vector<std::pair<std::wstring, double>> out;
    if (!c) return out;
    DWORD size = 0, count = 0;
    if (static_cast<DWORD>(PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count,
                                                        nullptr)) != static_cast<DWORD>(PDH_MORE_DATA) ||
        size == 0)
        return out;
    std::vector<BYTE> buf(size);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) != ERROR_SUCCESS)
        return out;
    for (DWORD i = 0; i < count; ++i) {
        DWORD st = items[i].FmtValue.CStatus;
        if (st == PDH_CSTATUS_VALID_DATA || st == PDH_CSTATUS_NEW_DATA)
            out.emplace_back(items[i].szName, items[i].FmtValue.doubleValue);
    }
    return out;
}

double CounterSum(PDH_HCOUNTER c) {
    double sum = 0;
    for (auto& [name, value] : CounterArray(c)) sum += value;
    return sum;
}

PDH_HCOUNTER AddCounter(PDH_HQUERY q, const wchar_t* path, const wchar_t* fallback = nullptr) {
    PDH_HCOUNTER c = nullptr;
    if (PdhAddEnglishCounterW(q, path, 0, &c) == ERROR_SUCCESS) return c;
    if (fallback && PdhAddEnglishCounterW(q, fallback, 0, &c) == ERROR_SUCCESS) return c;
    return nullptr;
}

std::wstring ProcessUserName(HANDLE process) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return L"";
    std::wstring result;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buf(size ? size : 1);
    if (size && GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
        wchar_t name[256], domain[256];
        DWORD nameLen = 256, domainLen = 256;
        SID_NAME_USE use;
        if (LookupAccountSidW(nullptr, tu->User.Sid, name, &nameLen, domain, &domainLen, &use)) result = name;
    }
    CloseHandle(token);
    return result;
}

std::wstring ImagePath(HANDLE process) {
    wchar_t buf[MAX_PATH * 2];
    DWORD len = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(process, 0, buf, &len)) return std::wstring(buf, len);
    return L"";
}

}  // namespace

void Sampler::Init() {
    LoadKernelFunctions();
    cpuCount_ = std::max<DWORD>(1, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    if (PdhOpenQueryW(nullptr, 0, &query_) == ERROR_SUCCESS) {
        cTotal_ = AddCounter(query_, L"\\Processor Information(_Total)\\% Processor Utility",
                             L"\\Processor(_Total)\\% Processor Time");
        cCores_ = AddCounter(query_, L"\\Processor Information(*)\\% Processor Utility",
                             L"\\Processor Information(*)\\% Processor Time");
        cPerf_ = AddCounter(query_, L"\\Processor Information(_Total)\\% Processor Performance");
        cFreq_ = AddCounter(query_, L"\\Processor Information(_Total)\\Processor Frequency");
        cDiskRead_ = AddCounter(query_, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec");
        cDiskWrite_ = AddCounter(query_, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec");
        cNetRecv_ = AddCounter(query_, L"\\Network Interface(*)\\Bytes Received/sec");
        cNetSent_ = AddCounter(query_, L"\\Network Interface(*)\\Bytes Sent/sec");
        cDiskReadEach_ = AddCounter(query_, L"\\PhysicalDisk(*)\\Disk Read Bytes/sec");
        cDiskWriteEach_ = AddCounter(query_, L"\\PhysicalDisk(*)\\Disk Write Bytes/sec");
        cDiskIdle_ = AddCounter(query_, L"\\PhysicalDisk(*)\\% Idle Time");
        cDiskLatency_ = AddCounter(query_, L"\\PhysicalDisk(*)\\Avg. Disk sec/Transfer");
        cNetRecvEach_ = cNetRecv_;
        cNetSentEach_ = cNetSent_;
        cNetBandwidth_ = AddCounter(query_, L"\\Network Interface(*)\\Current Bandwidth");
        cGpuEngine_ = AddCounter(query_, L"\\GPU Engine(*)\\Utilization Percentage");
        cGpuDedicated_ = AddCounter(query_, L"\\GPU Adapter Memory(*)\\Dedicated Usage");
        cGpuShared_ = AddCounter(query_, L"\\GPU Adapter Memory(*)\\Shared Usage");
        cCorePerf_ = AddCounter(query_, L"\\Processor Information(*)\\% Processor Performance");
        cCoreFreq_ = AddCounter(query_, L"\\Processor Information(*)\\Processor Frequency");
        cThermal_ = AddCounter(query_, L"\\Thermal Zone Information(*)\\High Precision Temperature");
        thermalTenths_ = cThermal_ != nullptr;
        if (!cThermal_) cThermal_ = AddCounter(query_, L"\\Thermal Zone Information(*)\\Temperature");
        cEnergy_ = AddCounter(query_, L"\\Energy Meter(*)\\Power");
        PdhCollectQueryData(query_);
    } else {
        query_ = nullptr;
    }
    NetTraceStart(netError_);
}

void Sampler::Shutdown() {
    NetTraceStop();
    if (query_) PdhCloseQuery(query_);
    query_ = nullptr;
}

bool Sampler::HasProcessNetwork() const { return NetTraceRunning(); }

void Sampler::Sample() {
    SampleSystem();
    SampleProcesses();
    haveBaseline_ = true;
}

// Windows' Energy Meter counters report the processor's RAPL energy sensors as milliwatts per instance:
// "rapl_package0_pkg" for the whole package, "rapl_package0_core3_core" for physical core 3, and on some CPUs
// "..._dram" or "..._pp1" (integrated graphics), which aren't part of the package total shown here.
void Sampler::SamplePower() {
    double package = 0, cores = 0;
    bool any = false;
    std::vector<double> perCore;
    for (auto& [rawName, milliwatts] : CounterArray(cEnergy_)) {
        std::wstring name = Lower(rawName);
        double watts = milliwatts / 1000.0;
        if (name.size() >= 4 && name.compare(name.size() - 4, 4, L"_pkg") == 0) {
            package += watts;
            any = true;
        } else if (size_t at = name.find(L"_core"); at != std::wstring::npos && name.size() > 5 &&
                                                    name.compare(name.size() - 5, 5, L"_core") == 0) {
            int index = _wtoi(name.c_str() + at + 5);
            if (index >= 0 && index < 1024) {
                if (perCore.size() <= static_cast<size_t>(index)) perCore.resize(static_cast<size_t>(index) + 1, 0.0);
                perCore[static_cast<size_t>(index)] += watts;
                cores += watts;
            }
        }
    }
    stats_.hasCpuPower = any;
    if (!any) return;
    stats_.cpuPowerW = package;
    stats_.coresPowerW = cores;
    stats_.corePowerW = perCore;
    stats_.cpuPowerPeakW = std::max(stats_.cpuPowerPeakW, package);
    ULONGLONG now = GetTickCount64();
    if (lastPowerTick_) stats_.cpuEnergyWh += package * static_cast<double>(now - lastPowerTick_) / 3600000.0;
    lastPowerTick_ = now;
}

void Sampler::SampleSystem() {
    double timesCpu = stats_.cpu;
    FILETIME idle, kernel, user;
    if (GetSystemTimes(&idle, &kernel, &user)) {
        ULONGLONG i = ToU64(idle), k = ToU64(kernel), u = ToU64(user);
        ULONGLONG di = i - prevIdle_, busyAll = (k - prevKernel_) + (u - prevUser_);
        if (prevKernel_ && busyAll > 0 && busyAll >= di) {
            timesCpu = 100.0 * static_cast<double>(busyAll - di) / static_cast<double>(busyAll);
            ULONGLONG dk = k - prevKernel_;  // kernel time includes idle time
            stats_.kernel = dk >= di ? 100.0 * static_cast<double>(dk - di) / static_cast<double>(busyAll) : 0.0;
        }
        prevIdle_ = i;
        prevKernel_ = k;
        prevUser_ = u;
    }

    double util = -1, perf = 0, freq = 0;
    std::vector<std::pair<int, double>> coreValues;
    bool pdhOk = query_ && PdhCollectQueryData(query_) == ERROR_SUCCESS;
    if (pdhOk) {
        if (!CounterValue(cTotal_, util)) util = -1;
        for (auto& [name, value] : CounterArray(cCores_)) {
            int group = 0, index = 0;
            if (name.find(L"_Total") == std::wstring::npos && swscanf(name.c_str(), L"%d,%d", &group, &index) == 2)
                coreValues.emplace_back(group * 1024 + index, std::clamp(value, 0.0, 100.0));
        }
        std::sort(coreValues.begin(), coreValues.end());
        if (CounterValue(cPerf_, perf) && CounterValue(cFreq_, freq)) {
            stats_.cpuMHz = freq * perf / 100.0;
            stats_.cpuPerformance = perf;
        }
        std::map<int, double> corePerf, coreFreq;
        auto coreKey = [](const std::wstring& name, int& key) {
            int group = 0, index = 0;
            if (name.find(L"_Total") != std::wstring::npos || swscanf(name.c_str(), L"%d,%d", &group, &index) != 2)
                return false;
            key = group * 1024 + index;
            return true;
        };
        for (auto& [name, value] : CounterArray(cCorePerf_)) {
            int k;
            if (coreKey(name, k)) corePerf[k] = value;
        }
        for (auto& [name, value] : CounterArray(cCoreFreq_)) {
            int k;
            if (coreKey(name, k)) coreFreq[k] = value;
        }
        stats_.coreMHz.clear();
        for (auto& [k, f] : coreFreq) stats_.coreMHz.push_back(f * (corePerf.count(k) ? corePerf[k] : 100.0) / 100.0);
        stats_.temperaturesC.clear();
        for (auto& [name, value] : CounterArray(cThermal_)) {
            double kelvin = thermalTenths_ ? value / 10.0 : value;
            if (kelvin > 200) stats_.temperaturesC.emplace_back(name, kelvin - 273.15);
        }
        stats_.diskRead = CounterSum(cDiskRead_);
        stats_.diskWrite = CounterSum(cDiskWrite_);
        stats_.netRecv = CounterSum(cNetRecv_);
        stats_.netSent = CounterSum(cNetSent_);
    }
    stats_.cpu = std::clamp(util >= 0 ? util : timesCpu, 0.0, 100.0);
    stats_.cores.clear();
    for (auto& cv : coreValues) stats_.cores.push_back(cv.second);

    stats_.mem.dwLength = sizeof(stats_.mem);
    GlobalMemoryStatusEx(&stats_.mem);
    stats_.perf.cb = sizeof(stats_.perf);
    GetPerformanceInfo(&stats_.perf, sizeof(stats_.perf));
    stats_.uptimeMs = GetTickCount64();

    if (pdhOk) {
        SampleDevices();
        SamplePower();
    }
    SampleTemperatures();
    if (!haveBaseline_) return;
    cpu.push(stats_.cpu);
    cpuPower.push(stats_.cpuPowerW);
    cpuMHz.push(stats_.cpuMHz);
    this->kernel.push(std::clamp(stats_.kernel, 0.0, 100.0));
    temperature.push(HottestCelsius());
    memUsedBytes.push(static_cast<double>(stats_.mem.ullTotalPhys - stats_.mem.ullAvailPhys));
    const auto& m = stats_.mem;
    mem.push(m.ullTotalPhys ? 100.0 * static_cast<double>(m.ullTotalPhys - m.ullAvailPhys) / m.ullTotalPhys : 0.0);
    diskRead.push(stats_.diskRead);
    diskWrite.push(stats_.diskWrite);
    netRecv.push(stats_.netRecv);
    netSent.push(stats_.netSent);
    if (cores.size() != stats_.cores.size()) cores.assign(stats_.cores.size(), Series{});
    for (size_t i = 0; i < stats_.cores.size(); ++i) cores[i].push(stats_.cores[i]);
}

void Sampler::SampleProcesses() {
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    ULONGLONG now = ToU64(nowFt);
    double wall = prevWall_ ? static_cast<double>(now - prevWall_) : 0.0;
    prevWall_ = now;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    std::unordered_map<DWORD, Prev> nextPrev;
    std::map<std::pair<DWORD, ULONGLONG>, Ident> nextIdents;
    // Network rates are deltas of the trace's running totals over the same interval as CPU.
    std::unordered_map<DWORD, NetBytes> netTotals;
    if (NetTraceRunning()) netTotals = NetTraceTotals();
    std::unordered_map<DWORD, std::pair<ULONGLONG, ULONGLONG>> nextNet;
    std::vector<ProcInfo> procs;
    DWORD threads = 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        threads += pe.cntThreads;
        if (pe.th32ProcessID == 0) continue;
        ProcInfo p;
        p.pid = pe.th32ProcessID;
        p.ppid = pe.th32ParentProcessID;
        p.name = pe.szExeFile;
        p.threads = pe.cntThreads;
        if (auto g = gpuByPid_.find(p.pid); g != gpuByPid_.end()) p.gpu = g->second;
        ProcessIdToSessionId(p.pid, &p.session);

        if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.pid)) {
            FILETIME created, exited, kernel, user;
            if (GetProcessTimes(h, &created, &exited, &kernel, &user)) {
                Prev cur{ToU64(kernel) + ToU64(user), 0, ToU64(created)};
                IO_COUNTERS io{};
                if (GetProcessIoCounters(h, &io))
                    cur.ioBytes = io.ReadTransferCount + io.WriteTransferCount + io.OtherTransferCount;
                auto it = prev_.find(p.pid);
                if (it != prev_.end() && it->second.created == cur.created && wall > 0) {
                    p.cpu = std::clamp(100.0 * static_cast<double>(cur.cpuTime - it->second.cpuTime) /
                                           (wall * cpuCount_),
                                       0.0, 100.0);
                    p.io = std::max(0.0, static_cast<double>(cur.ioBytes - it->second.ioBytes) / (wall / 1e7));
                }
                p.created = cur.created;
                nextPrev[p.pid] = cur;
                p.accessible = true;

                auto key = std::make_pair(p.pid, p.created);
                auto id = idents_.find(key);
                Ident ident = id != idents_.end() ? id->second : Ident{ProcessUserName(h), ImagePath(h)};
                p.user = ident.user;
                p.path = ident.path;
                nextIdents.emplace(key, std::move(ident));
            }
            PROCESS_MEMORY_COUNTERS_EX pmc{};
            pmc.cb = sizeof(pmc);
            if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
                p.memory = pmc.PrivateUsage;
            GetProcessHandleCount(h, &p.handles);
            p.priority = GetPriorityClass(h);
            p.efficiency = QueryEfficiency(h);
            CloseHandle(h);
        }
        if (p.pid == 4 && p.user.empty()) p.user = L"SYSTEM";
        if (auto n = netTotals.find(p.pid); n != netTotals.end()) {
            auto before = prevNet_.find(p.pid);
            if (before != prevNet_.end() && wall > 0) {
                double seconds = wall / 1e7;
                p.netRecv = static_cast<double>(n->second.received - before->second.first) / seconds;
                p.netSent = static_cast<double>(n->second.sent - before->second.second) / seconds;
            }
            nextNet[p.pid] = {n->second.received, n->second.sent};
        }
        procs.push_back(std::move(p));
    }
    CloseHandle(snap);
    prevNet_.swap(nextNet);
    prev_.swap(nextPrev);
    idents_.swap(nextIdents);
    procs_.swap(procs);
    stats_.threads = threads;
}

double Sampler::HottestCelsius() const {
    double hottest = 0;
    for (const auto& s : sensors) hottest = std::max(hottest, s.celsius);
    return hottest;
}

void Sampler::SampleTemperatures() {
    // Drive temperatures change slowly; querying them every few samples keeps the storage stack quiet.
    if (diskTempCountdown_-- <= 0) {
        diskTempCountdown_ = 5;
        diskTemps_.clear();
        for (const auto& d : disks) {
            DiskTemperature t;
            if (d.number >= 0 && QueryDiskTemperature(d.number, t)) diskTemps_[d.number] = t;
        }
    }
    for (auto& d : disks)
        if (auto it = diskTemps_.find(d.number); it != diskTemps_.end()) d.celsius = it->second.celsius;

    std::vector<TempSensor> fresh;
    for (const auto& [zone, c] : stats_.temperaturesC) {
        std::wstring name = zone.substr(zone.find_last_of(L".\\") == std::wstring::npos ? 0 : zone.find_last_of(L".\\") + 1);
        fresh.push_back({L"tz:" + zone, L"Thermal zone " + name, L"Motherboard / CPU", c, 0, 0, 0, 0, {}});
    }
    for (const auto& g : gpus)
        if (g.celsius > 0) fresh.push_back({L"gpu:" + g.key, g.label + L" (" + g.detail + L")", L"GPU", g.celsius, 0, 0, 0, 0, {}});
    for (const auto& d : disks) {
        auto it = diskTemps_.find(d.number);
        if (it == diskTemps_.end()) continue;
        DiskInfo info = GetDiskInfo(d.number);
        std::wstring name = d.label + (info.model.empty() ? L"" : L" (" + info.model + L")");
        fresh.push_back({L"disk:" + std::to_wstring(d.number), name, info.known ? (info.ssd ? L"SSD" : L"HDD") : L"Disk",
                         it->second.celsius, it->second.warning, it->second.critical, 0, 0, {}});
    }
    for (auto& f : fresh) {
        bool found = false;
        for (auto& old : sensors)
            if (old.key == f.key) {
                f.history = std::move(old.history);
                f.minSeen = std::min(old.minSeen, f.celsius);
                f.maxSeen = std::max(old.maxSeen, f.celsius);
                found = true;
            }
        if (!found) f.minSeen = f.maxSeen = f.celsius;
        if (haveBaseline_) f.history.push(f.celsius);
    }
    sensors.swap(fresh);
}

const Device* Sampler::FindDevice(const std::vector<Device>& list, const std::wstring& key) const {
    for (const auto& d : list)
        if (d.key == key) return &d;
    return nullptr;
}

// Merges freshly sampled values into the persistent device list, keeping history and dropping vanished devices.
void Sampler::UpdateDevices(std::vector<Device>& list, std::map<std::wstring, Device>& fresh) {
    std::vector<Device> next;
    for (auto& [key, f] : fresh) {
        Device d;
        for (auto& old : list)
            if (old.key == key) d = std::move(old);
        d.key = key;
        d.label = f.label;
        d.detail = f.detail;
        d.number = f.number;
        d.v1 = f.v1;
        d.v2 = f.v2;
        d.v3 = f.v3;
        d.v4 = f.v4;
        if (f.celsius > 0 || f.fanRpm > 0 || f.powerPercent > 0) {
            d.celsius = f.celsius;
            d.fanRpm = f.fanRpm;
            d.powerPercent = f.powerPercent;
        }
        if (haveBaseline_) {
            d.s1.push(d.v1);
            d.s2.push(d.v2);
            d.s3.push(d.v3);
        }
        next.push_back(std::move(d));
    }
    std::stable_sort(next.begin(), next.end(), [](const Device& a, const Device& b) {
        if (a.number != b.number) return a.number < b.number;
        return a.label < b.label;
    });
    list.swap(next);
}

void Sampler::SampleDevices() {
    // Disks: PDH instances look like "0 C:" or "1 D: E:".
    std::map<std::wstring, Device> disks;
    for (auto& [name, v] : CounterArray(cDiskReadEach_)) {
        if (name == L"_Total") continue;
        Device& d = disks[name];
        d.number = _wtoi(name.c_str());
        std::wstring letters = name.find(L' ') != std::wstring::npos ? name.substr(name.find(L' ') + 1) : L"";
        d.label = L"Disk " + std::to_wstring(d.number) + (letters.empty() ? L"" : L" (" + letters + L")");
        d.v1 = v;
    }
    for (auto& [name, v] : CounterArray(cDiskWriteEach_))
        if (disks.count(name)) disks[name].v2 = v;
    for (auto& [name, v] : CounterArray(cDiskIdle_))
        if (disks.count(name)) disks[name].v3 = std::clamp(100.0 - v, 0.0, 100.0);
    for (auto& [name, v] : CounterArray(cDiskLatency_))
        if (disks.count(name)) disks[name].v4 = v * 1000.0;
    UpdateDevices(this->disks, disks);

    // Network adapters: keep instances that match an adapter that is up, labelled by its friendly name.
    if (adapterRefresh_-- <= 0) {
        adapterRefresh_ = 10;
        adapterNames_.clear();
        for (const auto& a : GetNetAdapters())
            if (a.up) adapterNames_[a.pdhName] = {a.friendlyName.empty() ? a.description : a.friendlyName, a.description};
    }
    std::map<std::wstring, Device> nets;
    for (auto& [name, v] : CounterArray(cNetRecvEach_)) {
        auto it = adapterNames_.find(name);
        if (it == adapterNames_.end()) continue;
        Device& d = nets[name];
        d.label = it->second.first;
        d.detail = it->second.second;
        d.number = 1000;
        d.v1 = v;
    }
    for (auto& [name, v] : CounterArray(cNetSentEach_))
        if (nets.count(name)) nets[name].v2 = v;
    for (auto& [name, v] : CounterArray(cNetBandwidth_))
        if (nets.count(name)) nets[name].v4 = v;
    UpdateDevices(this->nets, nets);

    // GPUs: per adapter, utilization is the busiest engine type summed across processes, like Task Manager.
    std::map<std::wstring, std::map<std::wstring, double>> engines;
    auto luidOf = [](const std::wstring& name) -> std::wstring {
        size_t a = name.find(L"luid_");
        if (a == std::wstring::npos) return L"";
        size_t b = name.find(L"_phys", a);
        return name.substr(a, b == std::wstring::npos ? std::wstring::npos : b - a);
    };
    // Instances look like "pid_1234_luid_0x..._0x..._phys_0_eng_3_engtype_3D". A process's GPU usage is its
    // busiest engine, matching Task Manager.
    std::unordered_map<DWORD, std::map<std::wstring, double>> perPid;
    for (auto& [name, v] : CounterArray(cGpuEngine_)) {
        size_t t = name.find(L"engtype_");
        std::wstring type = t == std::wstring::npos ? L"" : name.substr(t + 8);
        std::wstring luid = luidOf(name);
        engines[luid][type] += v;
        if (name.rfind(L"pid_", 0) == 0) perPid[static_cast<DWORD>(_wtoi(name.c_str() + 4))][luid + type] += v;
    }
    gpuByPid_.clear();
    for (auto& [pid, byEngine] : perPid) {
        double busiest = 0;
        for (auto& [engine, v] : byEngine) busiest = std::max(busiest, v);
        gpuByPid_[pid] = std::clamp(busiest, 0.0, 100.0);
    }
    std::map<std::wstring, double> dedicated, shared;
    for (auto& [name, v] : CounterArray(cGpuDedicated_)) dedicated[luidOf(name)] += v;
    for (auto& [name, v] : CounterArray(cGpuShared_)) shared[luidOf(name)] += v;
    std::map<std::wstring, Device> gpus;
    int index = 0;
    for (const auto& g : GetGpuAdapters()) {
        Device& d = gpus[g.luidKey];
        d.number = index++;
        d.label = L"GPU " + std::to_wstring(d.number);
        d.detail = g.name;
        double busiest = 0;
        for (auto& [type, v] : engines[g.luidKey]) busiest = std::max(busiest, v);
        d.v1 = std::clamp(busiest, 0.0, 100.0);
        d.v2 = dedicated[g.luidKey];
        d.v3 = shared[g.luidKey];
        d.v4 = static_cast<double>(g.dedicated);
        GpuSensors sensors{};
        if (QueryGpuSensors(g.luid, sensors)) {
            d.celsius = sensors.celsius;
            d.fanRpm = sensors.fanRpm;
            d.powerPercent = sensors.powerPercent;
        }
    }
    UpdateDevices(this->gpus, gpus);
}

const ProcInfo* Sampler::Find(DWORD pid) const {
    for (const auto& p : procs_)
        if (p.pid == pid) return &p;
    return nullptr;
}

namespace {
// Opens pid with the given rights and verifies it is still the process sampled at `created`.
HANDLE OpenSame(DWORD pid, ULONGLONG created, DWORD access, DWORD& err) {
    HANDLE h = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) {
        err = GetLastError();
        return nullptr;
    }
    FILETIME c, e, k, u;
    if (!GetProcessTimes(h, &c, &e, &k, &u) || ToU64(c) != created) {
        CloseHandle(h);
        err = ERROR_NOT_FOUND;
        return nullptr;
    }
    err = ERROR_SUCCESS;
    return h;
}
}  // namespace

DWORD TerminatePid(DWORD pid, ULONGLONG created) {
    DWORD err;
    HANDLE h = OpenSame(pid, created, PROCESS_TERMINATE, err);
    if (!h) return err;
    if (!TerminateProcess(h, 1)) err = GetLastError();
    CloseHandle(h);
    return err;
}

DWORD SetPriorityPid(DWORD pid, ULONGLONG created, DWORD priorityClass) {
    DWORD err;
    HANDLE h = OpenSame(pid, created, PROCESS_SET_INFORMATION, err);
    if (!h) return err;
    if (!SetPriorityClass(h, priorityClass)) err = GetLastError();
    CloseHandle(h);
    return err;
}

DWORD SetEfficiencyPid(DWORD pid, ULONGLONG created, bool enable) {
    if (!g_setProcessInformation) return ERROR_NOT_SUPPORTED;
    DWORD err;
    HANDLE h = OpenSame(pid, created, PROCESS_SET_INFORMATION, err);
    if (!h) return err;
    PowerThrottling s{kThrottleVersion, kThrottleExecutionSpeed, enable ? kThrottleExecutionSpeed : 0};
    if (!g_setProcessInformation(h, kProcessPowerThrottling, &s, sizeof(s)))
        err = GetLastError();
    else if (!SetPriorityClass(h, enable ? IDLE_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS))
        err = GetLastError();
    CloseHandle(h);
    return err;
}

bool IsCriticalProcess(DWORD pid, const std::wstring& name) {
    if (pid <= 4 || pid == GetCurrentProcessId()) return true;
    static const wchar_t* critical[] = {L"csrss.exe",    L"smss.exe",  L"wininit.exe", L"winlogon.exe",
                                        L"services.exe", L"lsass.exe", L"Registry",    L"Memory Compression"};
    for (const wchar_t* c : critical)
        if (lstrcmpiW(name.c_str(), c) == 0) return true;
    bool isCritical = false;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        BOOL flag = FALSE;
        isCritical = IsProcessCritical(h, &flag) && flag;
        CloseHandle(h);
    }
    return isCritical;
}

}  // namespace tw
