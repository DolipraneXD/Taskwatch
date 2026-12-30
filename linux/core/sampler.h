#pragma once
#include "cpu.h"
#include "devices.h"
#include "gpu.h"
#include "power.h"
#include "processes.h"
#include "sensors.h"
#include "types.h"

#include <QElapsedTimer>

namespace tw {

// Reads the whole machine once per tick and keeps the last minute of history.
class Sampler {
public:
    explicit Sampler(const Roots& roots = {});
    // Takes one sample of everything.
    void Sample();
    // As Sample(), with the time since the last call given; tests use this.
    void SampleAfter(double seconds);

    const std::vector<ProcInfo>& Processes() const { return procs_; }
    const SystemStats& Stats() const { return stats_; }
    // Valid until the next sample.
    const ProcInfo* Find(int pid) const;
    const Roots& Root() const { return roots_; }
    const CpuInfo& Cpu() const { return cpuInfo_; }
    // 0 when the PC doesn't report it.
    double CpuCelsius() const;
    // The highest temperature anywhere in the PC.
    double HottestCelsius() const;
    // The card with the most memory of its own is taken as the main one, unless it is asleep.
    const Device* MainGpu() const;

    Series cpu, mem, diskRead, diskWrite, netRecv, netSent, cpuMHz, kernel, temperature, memUsedBytes, cpuPower;
    std::vector<Series> cores;
    std::vector<Device> disks, nets, gpus;
    std::vector<TempSensor> sensors;
    std::vector<SensorReading> readings;
    BatteryState battery;

private:
    // Load, clock and power of the processor.
    void SampleCpu();
    // Graphics cards report through their driver and not with the other sensors.
    void AddGpuTemperatures();
    // Stores the newest values for the graphs.
    void PushHistory();

    Roots roots_;
    CpuInfo cpuInfo_;
    DeviceReader devices_;
    ProcessReader processes_;
    PowerReader power_;
    GpuReader gpuReader_;
    std::vector<CpuTimes> prevCpu_;
    std::vector<ProcInfo> procs_;
    SystemStats stats_;
    QElapsedTimer clock_;
};

}  // namespace tw
