#pragma once
#include <QString>

#include <atomic>
#include <vector>

namespace tw {

enum class BenchKind { Cpu, Gpu, Disk };
struct BenchMetric {
    QString name, unit;
    double value = 0;
};
struct BenchResult {
    BenchKind kind = BenchKind::Cpu;
    qint64 timeMs = 0;
    QString target, error;
    std::vector<BenchMetric> metrics;
};

// Lets the page show progress and stop a running test from the UI thread.
struct BenchControl {
    std::atomic<bool> cancel{false};
    std::atomic<double> progress{0};
};
struct BenchSize {
    double cpuSeconds = 5, randomSeconds = 4;
    qint64 fileBytes = 1024LL * 1024 * 1024;
};
// These block for the whole test, so run them on another thread.
BenchResult RunCpuBench(BenchControl& control, const BenchSize& size = {});
// Needs about 1.5 times `fileBytes` of free space in `folder`. The test file never outlives the test.
BenchResult RunDiskBench(const QString& folder, BenchControl& control, const BenchSize& size = {});

// Earlier results, newest last, one line each in a file.
std::vector<BenchResult> LoadBenchHistory(const QString& file);
// Adds one result to the end of the file.
void AppendBenchHistory(const QString& file, const BenchResult& r);

}  // namespace tw
