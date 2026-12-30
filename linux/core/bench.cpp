#include "bench.h"

#include "files.h"

#include <QDateTime>
#include <QFile>
#include <QStorageInfo>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <thread>
#include <unistd.h>

namespace tw {
namespace {

using Clock = std::chrono::steady_clock;
constexpr size_t kBlock = 1024 * 1024, kSmall = 4096;
constexpr double kMB = 1024.0 * 1024.0;

// The kernels' results land here so the compiler can't throw the work away.
std::atomic<uint64_t> g_sink{0};

double Since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

// One step of the xorshift generator: fast random bits that the compiler can't work out in advance.
uint64_t Shuffle(uint64_t x) {
    x ^= x << 13;
    x ^= x >> 7;
    return x ^ (x << 17);
}

// One work unit, the same mix of integer and floating-point steps as in the Windows app.
uint64_t CpuKernel(uint64_t seed) {
    uint64_t x = seed | 1;
    double a = 0.5, b = 0.25;
    for (int i = 0; i < 65536; ++i) {
        x = Shuffle(x);
        const double t = static_cast<double>(x & 0xffff) * (1.0 / 65536.0);
        a = a * b + t;
        b = b * 0.999 + a * 0.001;
        if (a > 4.0) a -= 3.5;
    }
    return x + static_cast<uint64_t>(a * 1000.0);
}

// Work units per second with this many threads.
double CpuRate(unsigned threads, double seconds, const BenchControl& control) {
    std::atomic<uint64_t> units{0};
    const auto start = Clock::now();
    const auto work = [&](uint64_t seed) {
        uint64_t done = 0, sum = seed;
        while (!control.cancel && Since(start) < seconds) {
            sum += CpuKernel(sum + done);
            ++done;
        }
        g_sink += sum;
        units += done;
    };
    {
        std::vector<std::jthread> pool;
        for (unsigned i = 0; i < threads; ++i) pool.emplace_back(work, i * 7919 + 1);
    }
    return static_cast<double>(units) / Since(start);
}

struct FileCloser {
    int fd = -1;
    ~FileCloser() {
        if (fd >= 0) close(fd);
    }
};
using Buffer = std::unique_ptr<char, decltype(&std::free)>;

// Random data, so drives that compress can't cheat. Direct access needs an aligned buffer.
Buffer RandomBuffer() {
    Buffer buffer(static_cast<char*>(std::aligned_alloc(kSmall, kBlock)), &std::free);
    uint64_t x = 0x9E3779B97F4A7C15ULL;
    for (size_t i = 0; buffer && i < kBlock; i += sizeof(x)) {
        x = Shuffle(x);
        std::memcpy(buffer.get() + i, &x, sizeof(x));
    }
    return buffer;
}

// Moves the whole file once, a block at a time. Returns bytes per second, or -1 after an error.
template <class Move>
double Sequential(qint64 bytes, BenchControl& control, double from, double share, Move move) {
    const auto start = Clock::now();
    const qint64 blocks = bytes / static_cast<qint64>(kBlock);
    for (qint64 i = 0; i < blocks && !control.cancel; ++i) {
        if (move(static_cast<off_t>(i) * static_cast<off_t>(kBlock)) != static_cast<ssize_t>(kBlock)) return -1;
        control.progress = from + share * static_cast<double>(i + 1) / static_cast<double>(blocks);
    }
    return static_cast<double>(bytes) / std::max(1e-6, Since(start));
}

// Small reads at random places, the pattern that makes a PC feel fast or slow. Returns reads per second, or -1.
double RandomReads(int fd, char* buffer, const BenchSize& size, BenchControl& control) {
    const auto start = Clock::now();
    const uint64_t positions = static_cast<uint64_t>(size.fileBytes) / kSmall;
    uint64_t x = 88172645463325252ULL, count = 0;
    while (!control.cancel && Since(start) < size.randomSeconds) {
        x = Shuffle(x);
        if (pread(fd, buffer, kSmall, static_cast<off_t>(x % positions * kSmall)) != static_cast<ssize_t>(kSmall)) return -1;
        ++count;
        control.progress = 0.7 + 0.3 * Since(start) / size.randomSeconds;
    }
    return static_cast<double>(count) / std::max(1e-6, Since(start));
}

// Explains why the disk test can't run in this folder; empty when it can. Leaves half the file's size to spare.
QString DiskProblem(const QString& folder, const BenchSize& size) {
    const QStorageInfo space(folder);
    if (space.isValid() && space.bytesAvailable() >= size.fileBytes + size.fileBytes / 2) return {};
    return QStringLiteral("Not enough free space in that folder (the test needs about 1.5 GB).");
}

constexpr const char* kKinds[] = {"cpu", "gpu", "disk"};

}  // namespace

// Tests one thread first and then all of them, so the two numbers show how well the processor scales.
BenchResult RunCpuBench(BenchControl& control, const BenchSize& size) {
    BenchResult r;
    r.timeMs = QDateTime::currentMSecsSinceEpoch();
    const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    const QString unit = QStringLiteral("points");
    r.target = QStringLiteral("%1 threads").arg(threads);
    control.progress = 0.05;
    r.metrics.push_back({QStringLiteral("Single thread"), unit, CpuRate(1, size.cpuSeconds, control)});
    control.progress = 0.5;
    r.metrics.push_back({QStringLiteral("All threads"), unit, CpuRate(threads, size.cpuSeconds, control)});
    control.progress = 1;
    if (control.cancel) r.error = QStringLiteral("Stopped.");
    return r;
}

// Writes a file, reads it back in order, and then reads it at random places.
BenchResult RunDiskBench(const QString& folder, BenchControl& control, const BenchSize& size) {
    BenchResult r;
    r.kind = BenchKind::Disk;
    r.timeMs = QDateTime::currentMSecsSinceEpoch();
    r.target = folder;
    r.error = DiskProblem(folder, size);
    if (!r.error.isEmpty()) return r;
    const QByteArray path = QFile::encodeName(folder + QStringLiteral("/.taskwatch-benchmark-%1.tmp").arg(getpid()));
    // Direct, write-through access measures the drive and not a cache.
    const FileCloser f{open(path.constData(), O_RDWR | O_CREAT | O_EXCL | O_DIRECT | O_DSYNC | O_CLOEXEC, 0600)};
    if (f.fd < 0) {
        r.error = QStringLiteral("Couldn't create the test file: ") + QString::fromLocal8Bit(strerror(errno));
        return r;
    }
    // Without a name the file disappears when it is closed, even after a crash.
    unlink(path.constData());
    const Buffer buffer = RandomBuffer();
    char* data = buffer.get();
    const double write = Sequential(size.fileBytes, control, 0, 0.35, [&](off_t at) { return pwrite(f.fd, data, kBlock, at); });
    const double read = write < 0 ? -1 : Sequential(size.fileBytes, control, 0.35, 0.35, [&](off_t at) { return pread(f.fd, data, kBlock, at); });
    const double iops = read < 0 ? -1 : RandomReads(f.fd, data, size, control);
    if (iops < 0) r.error = QStringLiteral("The drive reported an error during the test.");
    if (control.cancel) r.error = QStringLiteral("Stopped.");
    r.metrics = {{QStringLiteral("Sequential write"), QStringLiteral("MB/s"), write / kMB},
                 {QStringLiteral("Sequential read"), QStringLiteral("MB/s"), read / kMB},
                 {QStringLiteral("Random 4 KB reads"), QStringLiteral("per second"), iops}};
    control.progress = 1;
    return r;
}

// Skips lines it doesn't understand, such as results of a newer version.
std::vector<BenchResult> LoadBenchHistory(const QString& file) {
    std::vector<BenchResult> out;
    for (const QByteArray& line : ReadBytes(file).split('\n')) {
        const QList<QByteArray> f = line.split('\t');
        if (f.size() < 6) continue;
        BenchResult r;
        r.timeMs = f[0].toLongLong();
        const auto kind = std::find(std::begin(kKinds), std::end(kKinds), f[1]);
        if (kind == std::end(kKinds)) continue;
        r.kind = static_cast<BenchKind>(kind - std::begin(kKinds));
        r.target = QString::fromUtf8(f[2]);
        for (qsizetype i = 3; i + 2 < f.size(); i += 3)
            r.metrics.push_back({QString::fromUtf8(f[i]), QString::fromUtf8(f[i + 2]), f[i + 1].toDouble()});
        out.push_back(std::move(r));
    }
    return out;
}

// One line per result: time, kind, target, then name, value and unit of each measurement.
void AppendBenchHistory(const QString& file, const BenchResult& r) {
    QByteArray line = QByteArray::number(r.timeMs) + '\t' + kKinds[static_cast<size_t>(r.kind)] + '\t' + QString(r.target).replace(QLatin1Char('\t'), QLatin1Char(' ')).toUtf8();
    for (const BenchMetric& m : r.metrics) line += '\t' + m.name.toUtf8() + '\t' + QByteArray::number(m.value, 'f', 1) + '\t' + m.unit.toUtf8();
    QFile f(file);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) f.write(line + '\n');
}

}  // namespace tw
