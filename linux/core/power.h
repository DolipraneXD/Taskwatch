#pragma once
#include "files.h"
#include "types.h"

#include <map>

namespace tw {

// CPU power from the kernel's RAPL energy counters.
class PowerReader {
public:
    explicit PowerReader(Roots roots) : roots_(std::move(roots)) {}
    // Updates the power values in the statistics.
    void Sample(double seconds, SystemStats& stats);

private:
    // Watts since the last call, following the counter when it wraps.
    std::optional<double> Watts(const QString& dir, double seconds);
    Roots roots_;
    std::map<QString, double> prev_;
};

struct BatteryInfo {
    QString id, maker, model, chemistry;
    // Wh, or 0 when the battery doesn't say.
    double designWh = 0, fullWh = 0;
    int cycles = 0;
    double HealthPercent() const { return designWh > 0 ? std::min(100.0, fullWh / designWh * 100.0) : 0; }
};
struct BatteryState {
    bool present = false, onAc = false, charging = false, full = false;
    int percent = 0;
    // Watts, positive while charging and negative while draining.
    double watts = 0, volts = 0, remainingWh = 0;
    // Seconds to empty, or to full while charging; -1 when unknown.
    qint64 secondsLeft = -1;
};
// The laptop's own battery. Mice, phones and headsets that report a battery are left out.
std::optional<BatteryInfo> ReadBatteryInfo(const Roots& roots);
// What the battery is doing right now.
BatteryState ReadBatteryState(const Roots& roots);

}  // namespace tw
