#include "cpu.h"

#include <algorithm>
#include <map>
#include <set>

namespace tw {
namespace {

QString CpuDir(const Roots& r, int n) { return r.sys + QStringLiteral("/devices/system/cpu/cpu%1").arg(n); }

// The clock speeds from /proc/cpuinfo, for PCs without cpufreq files, such as virtual machines.
std::vector<double> MHzFromCpuinfo(const Roots& roots) {
    std::vector<double> out;
    for (const QByteArray& line : ReadBytes(roots.proc + QStringLiteral("/cpuinfo")).split('\n'))
        if (line.startsWith("cpu MHz")) out.push_back(line.mid(line.indexOf(':') + 1).trimmed().toDouble());
    return out;
}

// "48K" or "18M" from the cache folder.
double ParseCacheSize(const QByteArray& text) {
    if (text.isEmpty()) return 0;
    const char unit = text.back();
    const double n = (unit == 'K' || unit == 'M') ? text.chopped(1).toDouble() : text.toDouble();
    if (unit == 'K') return n * 1024;
    return unit == 'M' ? n * 1024 * 1024 : n;
}

// "L1d", "L1i", "L2" and so on.
QString CacheName(const QString& dir) {
    const QString type = ReadText(dir + QStringLiteral("/type"));
    const QString suffix = type == QLatin1String("Data") ? QStringLiteral("d")
                           : type == QLatin1String("Instruction") ? QStringLiteral("i")
                                                                  : QString();
    return QStringLiteral("L") + ReadText(dir + QStringLiteral("/level")) + suffix;
}

// A cache shared by several processors shows up under each of them, so it is counted once per sharing group.
std::vector<std::pair<QString, double>> ReadCaches(const Roots& roots, int threads) {
    std::map<QString, double> total;
    std::set<QString> seen;
    for (int n = 0; n < threads; ++n) {
        const QString base = CpuDir(roots, n) + QStringLiteral("/cache");
        for (const QString& index : ListNames(base)) {
            if (!index.startsWith(QLatin1String("index"))) continue;
            const QString dir = base + QLatin1Char('/') + index;
            const QString name = CacheName(dir);
            if (!seen.insert(name + QLatin1Char('@') + ReadText(dir + QStringLiteral("/shared_cpu_list"))).second)
                continue;
            total[name] += ParseCacheSize(ReadBytes(dir + QStringLiteral("/size")).trimmed());
        }
    }
    return {total.begin(), total.end()};
}

// Counts real cores. Threads of one core share their package and core numbers.
void CountCores(const Roots& roots, CpuInfo& info) {
    std::set<QString> cores, sockets;
    for (int n = 0; n < info.threads; ++n) {
        const QString topology = CpuDir(roots, n) + QStringLiteral("/topology");
        const QString socket = ReadText(topology + QStringLiteral("/physical_package_id"));
        sockets.insert(socket);
        cores.insert(socket + QLatin1Char(':') + ReadText(topology + QStringLiteral("/core_id")));
    }
    info.sockets = std::max<int>(1, static_cast<int>(sockets.size()));
    info.cores = static_cast<int>(cores.size());
}

}  // namespace

// The first line is the whole machine, and every following "cpu" line is one processor.
std::vector<CpuTimes> ParseCpuTimes(const QByteArray& stat) {
    std::vector<CpuTimes> out;
    for (const QByteArray& line : stat.split('\n')) {
        if (!line.startsWith("cpu")) break;
        const QList<QByteArray> f = Fields(line);
        // user nice system idle iowait irq softirq steal; guest time is already inside user.
        if (f.size() < 8) continue;
        CpuTimes t;
        for (qsizetype i = 1; i < std::min<qsizetype>(f.size(), 9); ++i) t.total += f[i].toULongLong();
        t.idle = f[4].toULongLong() + f[5].toULongLong();
        t.kernel = f[3].toULongLong() + f[6].toULongLong() + f[7].toULongLong();
        out.push_back(t);
    }
    return out;
}

// Busy time as a share of all time between two samples.
CpuLoad LoadBetween(const CpuTimes& before, const CpuTimes& now) {
    if (now.total <= before.total) return {};
    const double span = static_cast<double>(now.total - before.total);
    // iowait may go backwards, so the differences are signed.
    const double idle = static_cast<double>(now.idle) - static_cast<double>(before.idle);
    const double kernel = static_cast<double>(now.kernel) - static_cast<double>(before.kernel);
    return {std::clamp((span - idle) / span * 100.0, 0.0, 100.0), std::clamp(kernel / span * 100.0, 0.0, 100.0)};
}

// The current clock of every processor, or an empty list when the PC doesn't report it.
std::vector<double> ReadCoreMHz(const Roots& roots, int cores) {
    std::vector<double> out;
    for (int n = 0; n < cores; ++n) {
        const auto khz = ReadNumber(CpuDir(roots, n) + QStringLiteral("/cpufreq/scaling_cur_freq"));
        if (!khz) return MHzFromCpuinfo(roots);
        out.push_back(*khz / 1000.0);
    }
    return out;
}

// Facts that don't change while the PC runs, so they are read once.
CpuInfo ReadCpuInfo(const Roots& roots) {
    CpuInfo info;
    std::map<QByteArray, QByteArray> first;
    for (const QByteArray& line : ReadBytes(roots.proc + QStringLiteral("/cpuinfo")).split('\n')) {
        const qsizetype colon = line.indexOf(':');
        if (colon < 0) continue;
        const QByteArray key = line.left(colon).trimmed();
        if (key == "processor") ++info.threads;
        first.emplace(key, line.mid(colon + 1).trimmed());
    }
    info.name = QString::fromUtf8(first["model name"]);
    info.vendor = QString::fromUtf8(first["vendor_id"]);
    info.microcode = QString::fromUtf8(first["microcode"]);
    info.flags = QString::fromUtf8(first["flags"]).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    CountCores(roots, info);
    for (int n = 0; n < info.threads; ++n) {
        const QString dir = CpuDir(roots, n) + QStringLiteral("/cpufreq/cpuinfo_");
        info.maxMHz = std::max(info.maxMHz, ReadNumber(dir + QStringLiteral("max_freq")).value_or(0) / 1000.0);
    }
    info.minMHz = ReadNumber(CpuDir(roots, 0) + QStringLiteral("/cpufreq/cpuinfo_min_freq")).value_or(0) / 1000.0;
    info.caches = ReadCaches(roots, info.threads);
    return info;
}

}  // namespace tw
