#pragma once
#include "files.h"

#include <vector>

namespace tw {

struct CpuTimes {
    quint64 total = 0, idle = 0, kernel = 0;
};
struct CpuLoad {
    double busy = 0, kernel = 0;
};

// The "cpu" lines of /proc/stat: the whole machine first, then each logical processor.
std::vector<CpuTimes> ParseCpuTimes(const QByteArray& stat);
// Percentages between two readings.
CpuLoad LoadBetween(const CpuTimes& before, const CpuTimes& now);
// The current clock of each logical processor in MHz; empty when the kernel doesn't say.
std::vector<double> ReadCoreMHz(const Roots& roots, int cores);

// Fixed facts about the processor.
struct CpuInfo {
    QString name, vendor, microcode;
    int sockets = 1, cores = 0, threads = 0;
    double maxMHz = 0, minMHz = 0;
    // "L1d" -> total bytes and so on, in display order.
    std::vector<std::pair<QString, double>> caches;
    QStringList flags;
};
// Name, core counts, clock range and caches. Values the PC doesn't report stay empty.
CpuInfo ReadCpuInfo(const Roots& roots);

}  // namespace tw
