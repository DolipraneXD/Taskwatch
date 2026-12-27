#include "sampler.h"

#include "memory.h"

#include <numeric>

namespace tw {

Sampler::Sampler(const Roots& roots)
    : roots_(roots), cpuInfo_(ReadCpuInfo(roots)), devices_(roots), processes_(roots), power_(roots), gpuReader_(roots) {}

// Measures the time since the last call itself, so the update speed can change at any moment.
void Sampler::Sample() {
    const double seconds = clock_.isValid() ? static_cast<double>(clock_.nsecsElapsed()) / 1e9 : 0;
    clock_.start();
    SampleAfter(seconds);
}

// The same with a given time, which makes tests repeatable.
void Sampler::SampleAfter(double seconds) {
    SampleCpu();
    stats_.mem = ParseMemInfo(ReadBytes(roots_.proc + QStringLiteral("/meminfo")));
    const QList<QByteArray> uptime = Fields(ReadBytes(roots_.proc + QStringLiteral("/uptime")));
    stats_.uptimeMs = uptime.isEmpty() ? 0 : static_cast<quint64>(uptime[0].toDouble() * 1000);
    devices_.Sample(seconds, disks, nets, stats_);
    power_.Sample(seconds, stats_);
    battery = ReadBatteryState(roots_);
    procs_ = processes_.Sample(prevCpu_.empty() ? 0 : prevCpu_[0].total, seconds);
    gpuReader_.Sample(seconds, gpus, procs_);
    readings = ReadSensors(roots_);
    AddGpuTemperatures();
    UpdateTemperatures(sensors, readings);
    stats_.processes = static_cast<int>(procs_.size());
    stats_.threads = std::accumulate(procs_.begin(), procs_.end(), 0, [](int n, const ProcInfo& p) { return n + p.threads; });
    PushHistory();
}

// Whole machine first, then every core.
void Sampler::SampleCpu() {
    const auto now = ParseCpuTimes(ReadBytes(roots_.proc + QStringLiteral("/stat")));
    const bool comparable = prevCpu_.size() == now.size() && !now.empty();
    stats_.cores.assign(now.empty() ? 0 : now.size() - 1, 0.0);
    if (comparable) {
        const CpuLoad all = LoadBetween(prevCpu_[0], now[0]);
        stats_.cpu = all.busy;
        stats_.kernel = all.kernel;
        for (size_t i = 1; i < now.size(); ++i) stats_.cores[i - 1] = LoadBetween(prevCpu_[i], now[i]).busy;
    }
    prevCpu_ = now;
    stats_.coreMHz = ReadCoreMHz(roots_, static_cast<int>(stats_.cores.size()));
    const double sum = std::accumulate(stats_.coreMHz.begin(), stats_.coreMHz.end(), 0.0);
    stats_.cpuMHz = stats_.coreMHz.empty() ? 0 : sum / static_cast<double>(stats_.coreMHz.size());
}

// NVIDIA's own driver doesn't appear among the kernel's monitors.
void Sampler::AddGpuTemperatures() {
    for (const Device& g : gpus) {
        const bool listed = std::any_of(readings.begin(), readings.end(),
                                        [&](const SensorReading& r) { return r.device == g.key; });
        if (g.celsius > 0 && !listed)
            readings.push_back({QStringLiteral("nvidia/") + g.key, QStringLiteral("nvidia"), g.key, g.detail,
                                QString::fromUtf8("°C"), g.celsius});
    }
}

// Moves all graphs on together, so they always cover the same minute.
void Sampler::PushHistory() {
    cpu.push(stats_.cpu);
    kernel.push(stats_.kernel);
    cpuMHz.push(stats_.cpuMHz);
    mem.push(stats_.mem.percent());
    memUsedBytes.push(stats_.mem.used());
    diskRead.push(stats_.diskRead);
    diskWrite.push(stats_.diskWrite);
    netRecv.push(stats_.netRecv);
    netSent.push(stats_.netSent);
    cpuPower.push(stats_.cpuPowerW);
    temperature.push(HottestCelsius());
    cores.resize(stats_.cores.size());
    for (size_t i = 0; i < cores.size(); ++i) cores[i].push(stats_.cores[i]);
}

// A process by its number, or null when it is gone.
const ProcInfo* Sampler::Find(int pid) const {
    const auto it = std::find_if(procs_.begin(), procs_.end(), [pid](const ProcInfo& p) { return p.pid == pid; });
    return it == procs_.end() ? nullptr : &*it;
}

// The hottest of the processor's sensors.
double Sampler::CpuCelsius() const {
    double c = 0;
    for (const TempSensor& s : sensors)
        if (s.kind == QLatin1String("Motherboard / CPU")) c = std::max(c, s.celsius);
    return c;
}

// Across every sensor; 0 when there are none.
double Sampler::HottestCelsius() const {
    double c = 0;
    for (const TempSensor& s : sensors) c = std::max(c, s.celsius);
    return c;
}

// An awake card is preferred to a sleeping one, and then the one with more memory.
const Device* Sampler::MainGpu() const {
    const Device* best = nullptr;
    for (const Device& g : gpus) {
        const bool better = !best || (best->asleep && !g.asleep) || (best->asleep == g.asleep && g.v4 > best->v4);
        if (better) best = &g;
    }
    return best;
}

}  // namespace tw
