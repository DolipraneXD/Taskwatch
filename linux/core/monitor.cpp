#include "monitor.h"

#include <QFile>

#include <cmath>

namespace tw {
namespace {

constexpr qint64 kMinute = 60 * 1000, kDay = 24 * 60 * kMinute, kWeek = 7 * kDay;
constexpr double kMB = 1024.0 * 1024.0;

using Readings = std::vector<SensorReading>;

// Adds one reading. The key must stay the same between samples, because the statistics are kept by it.
void Put(Readings& out, const QString& group, const QString& name, double value, const char* unit) {
    out.push_back({group + QLatin1Char('/') + name, group, group, name, QString::fromUtf8(unit), value});
}

// Load, clock and power of the processor, and the clock of every core.
void AddCpu(Readings& out, const Sampler& s) {
    const SystemStats& st = s.Stats();
    const QString group = QStringLiteral("CPU");
    Put(out, group, QStringLiteral("Load"), st.cpu, "%");
    Put(out, group, QStringLiteral("Kernel"), st.kernel, "%");
    Put(out, group, QStringLiteral("Average clock"), st.cpuMHz, "MHz");
    if (st.hasCpuPower) Put(out, group, QStringLiteral("Package power"), st.cpuPowerW, "W");
    for (size_t i = 0; i < st.coreMHz.size(); ++i)
        Put(out, group, QStringLiteral("CPU %1 clock").arg(i), st.coreMHz[i], "MHz");
}

// Values that a card doesn't report are left out instead of being shown as zero.
void AddGpus(Readings& out, const Sampler& s) {
    for (const Device& g : s.gpus) {
        if (g.asleep) continue;
        Put(out, g.detail, QStringLiteral("Load"), g.v1, "%");
        if (g.v4 > 0) Put(out, g.detail, QStringLiteral("Memory used"), g.v2 / kMB, "MB");
        if (g.powerW > 0) Put(out, g.detail, QStringLiteral("Power"), g.powerW, "W");
    }
}

// Speeds and activity of the drives and adapters.
void AddDisksAndNets(Readings& out, const Sampler& s) {
    for (const Device& d : s.disks) {
        Put(out, d.label, QStringLiteral("Active time"), d.v3, "%");
        Put(out, d.label, QStringLiteral("Read"), d.v1 / kMB, "MB/s");
        Put(out, d.label, QStringLiteral("Write"), d.v2 / kMB, "MB/s");
        Put(out, d.label, QStringLiteral("Response time"), d.v4, "ms");
    }
    for (const Device& n : s.nets) {
        Put(out, n.label, QStringLiteral("Receive"), n.v1 * 8 / 1e6, "Mbit/s");
        Put(out, n.label, QStringLiteral("Send"), n.v2 * 8 / 1e6, "Mbit/s");
    }
}

// One line of the battery history.
std::optional<BatterySample> ParseSample(const QByteArray& line) {
    const QList<QByteArray> f = line.split('\t');
    if (f.size() != 3 || f[0].toLongLong() <= 0) return std::nullopt;
    return BatterySample{f[0].toLongLong(), f[1].toInt(), f[2].toDouble()};
}

// The counterpart of ParseSample.
QByteArray SampleLine(const BatterySample& s) {
    return QByteArray::number(s.timeMs) + '\t' + QByteArray::number(s.percent) + '\t' + QByteArray::number(s.watts, 'f', 2) + '\n';
}

}  // namespace

// Everything the Sensors page lists, in the order it lists it.
std::vector<SensorReading> AllReadings(const Sampler& s) {
    Readings out;
    AddCpu(out, s);
    const MemInfo& m = s.Stats().mem;
    const QString memory = QStringLiteral("Memory"), battery = QStringLiteral("Battery");
    Put(out, memory, QStringLiteral("In use"), m.used() / kMB, "MB");
    Put(out, memory, QStringLiteral("Load"), m.percent(), "%");
    Put(out, memory, QStringLiteral("Swap used"), (m.swapTotal - m.swapFree) / kMB, "MB");
    for (SensorReading r : s.readings) {
        const QString kind = SensorKind(r.chip);
        r.device = kind == QLatin1String("Other") ? r.chip : QStringLiteral("%1 (%2)").arg(kind, r.device);
        out.push_back(r);
    }
    AddGpus(out, s);
    AddDisksAndNets(out, s);
    if (s.battery.present) {
        Put(out, battery, QStringLiteral("Charge"), s.battery.percent, "%");
        Put(out, battery, QStringLiteral("Power"), std::abs(s.battery.watts), "W");
    }
    return out;
}

// New sensors may appear at any time, such as when a device is plugged in.
void SensorStats::Add(const std::vector<SensorReading>& readings) {
    std::map<QString, Entry> old;
    for (const Entry& e : entries_) old.emplace(e.now.key, e);
    entries_.clear();
    for (const SensorReading& r : readings) {
        const auto it = old.find(r.key);
        Entry e = it != old.end() ? it->second : Entry{r, r.value, r.value};
        e.now = r;
        e.min = std::min(e.min, r.value);
        e.max = std::max(e.max, r.value);
        e.sum += r.value;
        ++e.count;
        entries_.push_back(e);
    }
}

// Loads what earlier runs recorded. Add removes what is too old.
BatteryHistory::BatteryHistory(QString file) : file_(std::move(file)) {
    for (const QByteArray& line : ReadBytes(file_).split('\n'))
        if (const auto s = ParseSample(line)) samples_.push_back(*s);
}

// Keeps one sample a minute and rewrites the file only when old entries leave it.
void BatteryHistory::Add(const BatteryState& s, qint64 nowMs) {
    if (!s.present || (!samples_.empty() && std::abs(nowMs - samples_.back().timeMs) < kMinute)) return;
    samples_.push_back({nowMs, s.percent, s.watts});
    QFile f(file_);
    if (nowMs - samples_.front().timeMs <= kWeek + kDay) {
        if (f.open(QIODevice::WriteOnly | QIODevice::Append)) f.write(SampleLine(samples_.back()));
        return;
    }
    // More than a day past the week: write the file again without the old part.
    std::erase_if(samples_, [nowMs](const BatterySample& x) { return nowMs - x.timeMs > kWeek; });
    if (!f.open(QIODevice::WriteOnly)) return;
    for (const BatterySample& x : samples_) f.write(SampleLine(x));
}

// A battery that drains gives the true number; otherwise the parts are added up.
PowerEstimate EstimatePower(const Sampler& s, int restW, int efficiencyPercent) {
    if (s.battery.present && !s.battery.onAc && s.battery.watts < 0) return {true, true, -s.battery.watts};
    if (!s.Stats().hasCpuPower) return {};
    double sum = s.Stats().cpuPowerW + restW;
    for (const Device& g : s.gpus) sum += g.powerW;
    return {true, false, sum * 100.0 / std::max(1, efficiencyPercent)};
}

}  // namespace tw
