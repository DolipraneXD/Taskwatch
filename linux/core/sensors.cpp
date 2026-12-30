#include "sensors.h"

#include <QFileInfo>
#include <QRegularExpression>

#include <map>

namespace tw {
namespace {

struct Unit {
    const char* prefix;
    const char* unit;
    double divide;
};
// Kernel files count in thousandths, and power in millionths.
constexpr Unit kUnits[] = {
    {"temp", "°C", 1e3}, {"fan", "RPM", 1}, {"in", "V", 1e3}, {"power", "W", 1e6}, {"curr", "A", 1e3}};

// The first letters of the file name tell what is measured, and in which fraction of a unit.
const Unit* UnitFor(const QString& prefix) {
    for (const Unit& u : kUnits)
        if (prefix == QLatin1String(u.prefix)) return &u;
    return nullptr;
}

// A limit in the unit of its sensor, or 0 when there is none.
double Limit(const QString& path, const Unit& unit) {
    const double v = ReadNumber(path).value_or(0) / unit.divide;
    // Some drives report an absurd limit such as 65261 °C to say they have none.
    return v > 0 && v < 200 ? v : 0;
}

// Which driver belongs to which part of the PC.
const std::map<QString, QString>& Kinds() {
    static const std::map<QString, QString> kinds{
        {"coretemp", "Motherboard / CPU"}, {"k10temp", "Motherboard / CPU"}, {"zenpower", "Motherboard / CPU"},
        {"cpu_thermal", "Motherboard / CPU"}, {"nvme", "Disk"}, {"drivetemp", "Disk"},
        {"amdgpu", "GPU"}, {"nouveau", "GPU"}, {"i915", "GPU"}, {"xe", "GPU"}, {"nvidia", "GPU"}};
    return kinds;
}

// One folder of /sys/class/hwmon, with all of its sensors.
void ReadChip(const QString& dir, std::vector<SensorReading>& out) {
    static const QRegularExpression pattern(QStringLiteral("^(temp|fan|in|power|curr)(\\d+)_(?:input|average)$"));
    const QString chip = ReadText(dir + QStringLiteral("/name"));
    const QString device = QFileInfo(QFileInfo(dir + QStringLiteral("/device")).canonicalFilePath()).fileName();
    for (const QString& file : ListNames(dir)) {
        const auto m = pattern.match(file);
        const Unit* unit = m.hasMatch() ? UnitFor(m.captured(1)) : nullptr;
        const auto raw = unit ? ReadNumber(dir + QLatin1Char('/') + file) : std::nullopt;
        if (!raw) continue;
        const QString id = m.captured(1) + m.captured(2);
        const QString base = dir + QLatin1Char('/') + id;
        SensorReading r{chip + QLatin1Char('/') + device + QLatin1Char('/') + id, chip, device,
                        ReadText(base + QStringLiteral("_label")), QString::fromUtf8(unit->unit), *raw / unit->divide};
        if (r.name.isEmpty()) r.name = id;
        if (m.captured(1) == QLatin1String("temp")) {
            r.warning = Limit(base + QStringLiteral("_max"), *unit);
            r.critical = Limit(base + QStringLiteral("_crit"), *unit);
        }
        out.push_back(r);
    }
}

// "CPU Core 8", "SSD Composite (nvme1)", or the chip's own name.
QString FriendlyName(const SensorReading& r) {
    const QString kind = SensorKind(r.chip);
    if (kind == QLatin1String("Motherboard / CPU")) return QStringLiteral("CPU ") + r.name;
    if (r.chip == QLatin1String("acpitz")) return QStringLiteral("Mainboard ") + r.name;
    const QString chip = r.chip == QLatin1String("nvme") ? QStringLiteral("SSD") : r.chip;
    return r.device.isEmpty() ? chip + QLatin1Char(' ') + r.name : QStringLiteral("%1 %2 (%3)").arg(chip, r.name, r.device);
}

}  // namespace

// The group a sensor is listed under.
QString SensorKind(const QString& chip) {
    const auto it = Kinds().find(chip);
    if (it != Kinds().end()) return it->second;
    return chip.startsWith(QLatin1String("BAT")) ? QStringLiteral("Battery") : QStringLiteral("Other");
}

// Every sensor the kernel's drivers offer. No extra driver is installed for it.
std::vector<SensorReading> ReadSensors(const Roots& roots) {
    std::vector<SensorReading> out;
    const QString base = roots.sys + QStringLiteral("/class/hwmon");
    for (const QString& name : ListNames(base)) ReadChip(base + QLatin1Char('/') + name, out);
    return out;
}

// Keeps each sensor's history, and drops sensors that disappeared.
void UpdateTemperatures(std::vector<TempSensor>& list, const std::vector<SensorReading>& readings) {
    std::vector<TempSensor> fresh;
    for (const SensorReading& r : readings) {
        // Unused inputs read 0 or below on a machine that is clearly warmer than that.
        if (r.unit != QString::fromUtf8("°C") || r.value <= 0) continue;
        const auto old = std::find_if(list.begin(), list.end(), [&](const TempSensor& t) { return t.key == r.key; });
        TempSensor t = old != list.end() ? *old : TempSensor{};
        const bool first = t.key.isEmpty();
        t.key = r.key;
        t.name = FriendlyName(r);
        t.kind = SensorKind(r.chip);
        t.celsius = r.value;
        t.warning = r.warning;
        t.critical = r.critical;
        t.minSeen = first ? r.value : std::min(t.minSeen, r.value);
        t.maxSeen = first ? r.value : std::max(t.maxSeen, r.value);
        t.history.push(r.value);
        fresh.push_back(t);
    }
    list = std::move(fresh);
}

}  // namespace tw
