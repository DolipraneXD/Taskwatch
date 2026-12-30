#pragma once
#include "sampler.h"

#include <map>

namespace tw {

// Every value the machine reports, grouped by device, for the Sensors page.
std::vector<SensorReading> AllReadings(const Sampler& s);

// Lowest, highest and average of each reading since the start or the last reset.
class SensorStats {
public:
    struct Entry {
        SensorReading now;
        double min = 0, max = 0, sum = 0;
        int count = 0;
        double Average() const { return count ? sum / count : 0; }
    };
    // Updates the lowest, highest and average value of each reading.
    void Add(const std::vector<SensorReading>& readings);
    void Reset() { entries_.clear(); }
    const std::vector<Entry>& Entries() const { return entries_; }

private:
    std::vector<Entry> entries_;
};

struct BatterySample {
    qint64 timeMs = 0;
    int percent = 0;
    double watts = 0;
};
// One charge reading a minute for the last seven days, kept in a file between runs.
class BatteryHistory {
public:
    explicit BatteryHistory(QString file);
    // Ignores calls that come less than a minute after the last one.
    void Add(const BatteryState& s, qint64 nowMs);
    const std::vector<BatterySample>& Samples() const { return samples_; }

private:
    QString file_;
    std::vector<BatterySample> samples_;
};

struct PowerEstimate {
    // `measured` means the battery itself reported the figure.
    bool known = false, measured = false;
    double watts = 0;
};
// The whole PC's draw: the battery's own reading when it is draining, else CPU, GPU and a fixed rest over the power
// supply's efficiency.
PowerEstimate EstimatePower(const Sampler& s, int restW, int efficiencyPercent);

}  // namespace tw
