#include "devices.h"

#include <QFileInfo>

namespace tw {
namespace {

// Diskstats counts in 512-byte sectors whatever the drive's real sector size is.
constexpr quint64 kSector = 512;

// Counter difference per second. A counter that went backwards was reset, which counts as no traffic.
double Rate(quint64 before, quint64 now, double seconds) {
    return now > before && seconds > 0 ? static_cast<double>(now - before) / seconds : 0.0;
}

// Stores the newest values in the graphs and as the latest numbers.
void Push(Device& d) {
    d.s1.push(d.v1);
    d.s2.push(d.v2);
    d.s3.push(d.v3);
}

// Average time a request took since the last sample.
double ResponseMs(const DiskCounters& a, const DiskCounters& b) {
    const quint64 ops = (b.reads + b.writes) - (a.reads + a.writes);
    return ops > 0 && b.waitMs > a.waitMs ? static_cast<double>(b.waitMs - a.waitMs) / static_cast<double>(ops) : 0.0;
}

// A friendly name for the adapter's kind.
QString NetLabel(const QString& sysDir, const QString& name) {
    if (QFileInfo::exists(sysDir + QStringLiteral("/wireless"))) return QStringLiteral("Wi-Fi (%1)").arg(name);
    if (QFileInfo::exists(sysDir + QStringLiteral("/device"))) return QStringLiteral("Ethernet (%1)").arg(name);
    return QStringLiteral("Virtual (%1)").arg(name);
}

}  // namespace

// Reads /proc/diskstats. Its sector counts always mean 512 bytes, whatever the drive uses.
std::map<QString, DiskCounters> ParseDiskStats(const QByteArray& text) {
    std::map<QString, DiskCounters> out;
    for (const QByteArray& line : text.split('\n')) {
        const QList<QByteArray> f = Fields(line);
        if (f.size() < 14) continue;
        out[QString::fromUtf8(f[2])] = {f[3].toULongLong(),  f[5].toULongLong() * kSector,
                                        f[7].toULongLong(),  f[9].toULongLong() * kSector,
                                        f[12].toULongLong(), f[6].toULongLong() + f[10].toULongLong()};
    }
    return out;
}

// Reads /proc/net/dev, where the numbers may touch the colon after the name.
std::map<QString, NetCounters> ParseNetDev(const QByteArray& text) {
    std::map<QString, NetCounters> out;
    for (const QByteArray& line : text.split('\n')) {
        const qsizetype colon = line.indexOf(':');
        const QList<QByteArray> f = colon < 0 ? QList<QByteArray>() : Fields(line.mid(colon + 1));
        if (f.size() >= 9) out[QString::fromUtf8(line.left(colon).trimmed())] = {f[0].toULongLong(), f[8].toULongLong()};
    }
    return out;
}

// Finds the device by its key or adds it, so its history survives between samples.
Device& DeviceFor(std::vector<Device>& list, const QString& key) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const Device& d) { return d.key == key; });
    if (it != list.end()) return *it;
    Device d;
    d.key = key;
    list.push_back(d);
    return list.back();
}

// Removes devices that were unplugged since the last sample.
void DropMissing(std::vector<Device>& list, const QStringList& present) {
    std::erase_if(list, [&](const Device& d) { return !present.contains(d.key); });
}

// Disks and adapters share one clock, so their rates cover the same span.
void DeviceReader::Sample(double seconds, std::vector<Device>& disks, std::vector<Device>& nets, SystemStats& stats) {
    SampleDisks(seconds, disks, stats);
    SampleNets(seconds, nets, stats);
}

// Whole disks only. Partitions would count the same bytes twice.
void DeviceReader::SampleDisks(double seconds, std::vector<Device>& disks, SystemStats& stats) {
    const auto now = ParseDiskStats(ReadBytes(roots_.proc + QStringLiteral("/diskstats")));
    stats.diskRead = stats.diskWrite = 0;
    QStringList present;
    for (const auto& [name, c] : now) {
        // Only real drives have a device link; partitions, zram and loop devices don't.
        const QString dir = roots_.sys + QStringLiteral("/block/") + name;
        if (!QFileInfo::exists(dir + QStringLiteral("/device"))) continue;
        present << name;
        Device& d = DeviceFor(disks, name);
        if (d.label.isEmpty()) {
            d.label = QStringLiteral("Disk (%1)").arg(name);
            d.detail = ReadText(dir + QStringLiteral("/device/model"));
        }
        const auto before = prevDisks_.find(name);
        if (before == prevDisks_.end()) continue;
        d.v1 = Rate(before->second.readBytes, c.readBytes, seconds);
        d.v2 = Rate(before->second.writeBytes, c.writeBytes, seconds);
        d.v3 = std::min(100.0, Rate(before->second.busyMs, c.busyMs, seconds) / 10.0);
        d.v4 = ResponseMs(before->second, c);
        Push(d);
        stats.diskRead += d.v1;
        stats.diskWrite += d.v2;
    }
    DropMissing(disks, present);
    prevDisks_ = now;
}

// Skips the loopback adapter, which never leaves the PC.
void DeviceReader::SampleNets(double seconds, std::vector<Device>& nets, SystemStats& stats) {
    const auto now = ParseNetDev(ReadBytes(roots_.proc + QStringLiteral("/net/dev")));
    stats.netRecv = stats.netSent = 0;
    QStringList present;
    for (const auto& [name, c] : now) {
        const QString dir = roots_.sys + QStringLiteral("/class/net/") + name;
        if (name == QLatin1String("lo") || ReadText(dir + QStringLiteral("/operstate")) == QLatin1String("down")) continue;
        present << name;
        Device& d = DeviceFor(nets, name);
        d.label = NetLabel(dir, name);
        // Wireless adapters have no speed file and report -1 when idle.
        d.v4 = std::max(0.0, ReadNumber(dir + QStringLiteral("/speed")).value_or(0)) * 1e6;
        const auto before = prevNets_.find(name);
        if (before == prevNets_.end()) continue;
        d.v1 = Rate(before->second.received, c.received, seconds);
        d.v2 = Rate(before->second.sent, c.sent, seconds);
        Push(d);
        // Bridge and tunnel traffic also passes through a real adapter, so only those count in the total.
        if (!QFileInfo::exists(dir + QStringLiteral("/device"))) continue;
        stats.netRecv += d.v1;
        stats.netSent += d.v2;
    }
    DropMissing(nets, present);
    prevNets_ = now;
}

}  // namespace tw
