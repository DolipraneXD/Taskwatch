#include "power.h"

#include <QFileInfo>

#include <cmath>

namespace tw {
namespace {

QString SupplyRoot(const Roots& r) { return r.sys + QStringLiteral("/class/power_supply/"); }

// The PC's own battery. Phones and headsets appear in the same place, marked as devices.
QString FindBattery(const Roots& roots) {
    for (const QString& name : ListNames(SupplyRoot(roots))) {
        const QString dir = SupplyRoot(roots) + name;
        const bool system = ReadText(dir + QStringLiteral("/scope")) != QLatin1String("Device");
        if (system && ReadText(dir + QStringLiteral("/type")) == QLatin1String("Battery")) return dir;
    }
    return {};
}

double Micro(const QString& path) { return ReadNumber(path).value_or(0) / 1e6; }

// Batteries count either energy (Wh) or charge (Ah); charge becomes energy at the pack's design voltage.
double WattHours(const QString& dir, const QString& what) {
    const double energy = Micro(dir + QStringLiteral("/energy_") + what);
    if (energy > 0) return energy;
    double volts = Micro(dir + QStringLiteral("/voltage_min_design"));
    if (volts <= 0) volts = Micro(dir + QStringLiteral("/voltage_now"));
    return Micro(dir + QStringLiteral("/charge_") + what) * volts;
}

// Some batteries report power and others current and voltage.
double DrawWatts(const QString& dir, double volts) {
    const double power = std::abs(Micro(dir + QStringLiteral("/power_now")));
    return power > 0 ? power : std::abs(Micro(dir + QStringLiteral("/current_now"))) * volts;
}

// True when any charger or USB supply says it is connected.
bool OnMains(const Roots& roots) {
    for (const QString& name : ListNames(SupplyRoot(roots))) {
        const QString dir = SupplyRoot(roots) + name;
        const QString type = ReadText(dir + QStringLiteral("/type"));
        const bool plug = type == QLatin1String("Mains") || type == QLatin1String("USB");
        if (plug && ReadNumber(dir + QStringLiteral("/online")).value_or(0) > 0) return true;
    }
    return false;
}

// Time until empty or full at the present rate; -1 when nothing flows.
qint64 SecondsLeft(const BatteryState& s, double fullWh) {
    // Below half a watt the estimate would jump between days and weeks.
    if (std::abs(s.watts) < 0.5) return -1;
    const double wh = s.charging ? fullWh - s.remainingWh : s.remainingWh;
    return static_cast<qint64>(std::max(0.0, wh) / std::abs(s.watts) * 3600.0);
}

}  // namespace

// Power between two readings of an energy counter, which starts again at zero from time to time.
std::optional<double> PowerReader::Watts(const QString& dir, double seconds) {
    const auto now = ReadNumber(dir + QStringLiteral("/energy_uj"));
    if (!now) return std::nullopt;
    const auto it = prev_.find(dir);
    const double before = it == prev_.end() ? *now : it->second;
    prev_[dir] = *now;
    double used = *now - before;
    if (used < 0) used += ReadNumber(dir + QStringLiteral("/max_energy_range_uj")).value_or(0);
    return seconds > 0 ? std::max(0.0, used) / 1e6 / seconds : 0.0;
}

// Adds up the processor packages. Only root may read them on most systems, so the reason is noted too.
void PowerReader::Sample(double seconds, SystemStats& stats) {
    const QString base = roots_.sys + QStringLiteral("/class/powercap/");
    stats.hasCpuPower = stats.cpuPowerDenied = false;
    stats.cpuPowerW = stats.coresPowerW = 0;
    for (const QString& zone : ListNames(base)) {
        // intel-rapl-mmio repeats the package that intel-rapl already reports. AMD uses the intel-rapl name too.
        if (!zone.startsWith(QLatin1String("intel-rapl:"))) continue;
        const QString dir = base + zone;
        const QString name = ReadText(dir + QStringLiteral("/name"));
        const bool package = name.startsWith(QLatin1String("package"));
        if (!package && name != QLatin1String("core")) continue;
        const auto watts = Watts(dir, seconds);
        stats.cpuPowerDenied = stats.cpuPowerDenied || !watts;
        stats.hasCpuPower = stats.hasCpuPower || (package && watts);
        (package ? stats.cpuPowerW : stats.coresPowerW) += watts.value_or(0);
    }
    stats.cpuPowerPeakW = std::max(stats.cpuPowerPeakW, stats.cpuPowerW);
    stats.cpuEnergyWh += stats.cpuPowerW * seconds / 3600.0;
}

// Facts about the battery's age and size, which hardly change.
std::optional<BatteryInfo> ReadBatteryInfo(const Roots& roots) {
    const QString dir = FindBattery(roots);
    if (dir.isEmpty()) return std::nullopt;
    BatteryInfo b;
    b.id = QFileInfo(dir).fileName();
    b.maker = ReadText(dir + QStringLiteral("/manufacturer"));
    b.model = ReadText(dir + QStringLiteral("/model_name"));
    b.chemistry = ReadText(dir + QStringLiteral("/technology"));
    b.designWh = WattHours(dir, QStringLiteral("full_design"));
    b.fullWh = WattHours(dir, QStringLiteral("full"));
    b.cycles = static_cast<int>(ReadNumber(dir + QStringLiteral("/cycle_count")).value_or(0));
    return b;
}

// Charge and flow at this moment.
BatteryState ReadBatteryState(const Roots& roots) {
    BatteryState s;
    const QString dir = FindBattery(roots);
    s.onAc = dir.isEmpty() || OnMains(roots);
    if (dir.isEmpty()) return s;
    s.present = true;
    const QString status = ReadText(dir + QStringLiteral("/status"));
    s.charging = status == QLatin1String("Charging");
    s.full = status == QLatin1String("Full");
    s.percent = static_cast<int>(ReadNumber(dir + QStringLiteral("/capacity")).value_or(0));
    s.volts = Micro(dir + QStringLiteral("/voltage_now"));
    s.remainingWh = WattHours(dir, QStringLiteral("now"));
    s.watts = DrawWatts(dir, s.volts) * (s.charging ? 1 : -1);
    s.secondsLeft = SecondsLeft(s, WattHours(dir, QStringLiteral("full")));
    return s;
}

}  // namespace tw
