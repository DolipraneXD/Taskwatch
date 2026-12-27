#include "gpu.h"

#include "sysinfo.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

#include <set>

namespace tw {
namespace {

constexpr double kMiB = 1024.0 * 1024.0;
// After this many idle answers nvidia-smi is left alone for a while, so a laptop's card can go to sleep.
constexpr int kIdleAnswers = 5, kIdlePause = 30;
constexpr int kRescanEvery = 5;

// The exact model when the PCI list knows it, otherwise the maker.
QString CardName(const QString& dir, const QString& driver, const QString& pci) {
    const QString exact = GpuName(dir + QStringLiteral("/device"));
    if (!exact.isEmpty()) return exact;
    if (driver == QLatin1String("nvidia") || driver == QLatin1String("nouveau")) return QStringLiteral("NVIDIA graphics");
    if (driver == QLatin1String("amdgpu") || driver == QLatin1String("radeon")) return QStringLiteral("AMD graphics");
    if (driver == QLatin1String("i915") || driver == QLatin1String("xe")) return QStringLiteral("Intel graphics");
    return QStringLiteral("Graphics card %1").arg(pci);
}

// "drm-engine-render:\t1234 ns" lines, summed; the busiest engine would need per-engine history.
quint64 EngineNs(const QByteArray& line) {
    const QList<QByteArray> f = Fields(line.mid(line.indexOf(':') + 1));
    return f.size() == 2 && f[1] == "ns" ? f[0].toULongLong() : 0;
}

}  // namespace

// One line of comma-separated values per card. Values the card lacks arrive as "[N/A]".
std::map<QString, NvidiaReading> ParseNvidiaSmi(const QByteArray& csv) {
    std::map<QString, NvidiaReading> out;
    for (const QByteArray& line : csv.split('\n')) {
        const QList<QByteArray> f = line.split(',');
        if (f.size() < 7) continue;
        // nvidia-smi writes 00000000:01:00.0, the kernel 0000:01:00.0.
        const QString pci = QString::fromUtf8(f[0].trimmed()).toLower().right(12);
        out[pci] = {f[1].trimmed().toDouble(), f[2].trimmed().toDouble() * kMiB, f[3].trimmed().toDouble() * kMiB,
                    f[4].trimmed().toDouble(), f[5].trimmed().toDouble(), QString::fromUtf8(f[6].trimmed())};
    }
    return out;
}

// What one open graphics file has used so far, in the kernel's common format for all drivers.
std::optional<DrmUsage> ParseDrmFdinfo(const QByteArray& text) {
    DrmUsage u;
    for (const QByteArray& line : text.split('\n')) {
        if (line.startsWith("drm-pdev:"))
            u.pci = QString::fromUtf8(line.mid(9).trimmed());
        else if (line.startsWith("drm-client-id:"))
            u.client = line.mid(14).trimmed().toInt();
        else if (line.startsWith("drm-engine-") && !line.startsWith("drm-engine-capacity-"))
            u.busyNs += EngineNs(line);
    }
    return u.client >= 0 ? std::optional<DrmUsage>(u) : std::nullopt;
}

GpuReader::GpuReader(Roots roots, QObject* parent) : QObject(parent), roots_(std::move(roots)) {
    FindCards();
    connect(&smi_, &QProcess::finished, this, [this] {
        nvidia_ = ParseNvidiaSmi(smi_.readAllStandardOutput());
        const bool busy = std::any_of(nvidia_.begin(), nvidia_.end(), [](const auto& n) { return n.second.load > 0; });
        idleAnswers_ = busy ? 0 : idleAnswers_ + 1;
    });
}

// Lists the cards once. The card files stay the same while the PC runs.
void GpuReader::FindCards() {
    static const QRegularExpression card(QStringLiteral("^card\\d+$"));
    const QString base = roots_.sys + QStringLiteral("/class/drm/");
    for (const QString& name : ListNames(base)) {
        if (!card.match(name).hasMatch()) continue;
        const QString dir = base + name;
        const QString pci = QFileInfo(QFileInfo(dir + QStringLiteral("/device")).canonicalFilePath()).fileName();
        const QString driver =
            QFileInfo(QFileInfo(dir + QStringLiteral("/device/driver")).canonicalFilePath()).fileName();
        cards_.push_back({pci, dir, driver, CardName(dir, driver, pci)});
    }
}

// Asks each card in the way its driver supports.
void GpuReader::Sample(double seconds, std::vector<Device>& gpus, std::vector<ProcInfo>& procs) {
    SampleClients(seconds, procs);
    QStringList present;
    for (const Card& card : cards_) {
        present << card.pci;
        auto it = std::find_if(gpus.begin(), gpus.end(), [&](const Device& d) { return d.key == card.pci; });
        if (it == gpus.end()) {
            gpus.push_back({});
            it = std::prev(gpus.end());
            it->key = card.pci;
            it->label = QStringLiteral("GPU %1").arg(gpus.size() - 1);
            it->detail = card.name;
        }
        it->asleep = ReadText(card.dir + QStringLiteral("/device/power/runtime_status")) == QLatin1String("suspended");
        if (card.driver == QLatin1String("nvidia"))
            FillFromNvidia(card, *it);
        else
            FillFromSys(card, *it);
        it->s1.push(it->v1);
        it->s2.push(it->v2);
    }
    std::erase_if(gpus, [&](const Device& d) { return !present.contains(d.key); });
}

// AMD and Intel cards publish their numbers in /sys.
void GpuReader::FillFromSys(const Card& card, Device& d) const {
    const QString dev = card.dir + QStringLiteral("/device/");
    // amdgpu reports its load; Intel cards only have the clients' own counters.
    const auto load = ReadNumber(dev + QStringLiteral("gpu_busy_percent"));
    const auto clients = cardBusyNs_.find(card.pci);
    d.v1 = load ? *load : clients != cardBusyNs_.end() ? std::min(100.0, clients->second) : 0.0;
    d.v2 = ReadNumber(dev + QStringLiteral("mem_info_vram_used")).value_or(0);
    d.v4 = ReadNumber(dev + QStringLiteral("mem_info_vram_total")).value_or(0);
    for (const QString& hw : ListNames(dev + QStringLiteral("hwmon"))) {
        const QString base = dev + QStringLiteral("hwmon/") + hw;
        d.celsius = ReadNumber(base + QStringLiteral("/temp1_input")).value_or(0) / 1e3;
        d.fanRpm = ReadNumber(base + QStringLiteral("/fan1_input")).value_or(0);
        d.powerW = ReadNumber(base + QStringLiteral("/power1_average")).value_or(0) / 1e6;
    }
}

// NVIDIA's numbers come from its own tool, a moment later than the rest.
void GpuReader::FillFromNvidia(const Card& card, Device& d) {
    if (d.asleep) {
        idleAnswers_ = skip_ = 0;
        nvidia_.clear();
    } else {
        AskNvidia();
    }
    const auto it = nvidia_.find(card.pci);
    const NvidiaReading r = it != nvidia_.end() ? it->second : NvidiaReading{};
    d.v1 = r.load;
    d.v2 = r.memoryUsed;
    d.v4 = r.memoryTotal > 0 ? r.memoryTotal : d.v4;
    d.celsius = r.celsius;
    d.powerW = r.powerW;
    if (!r.name.isEmpty()) d.detail = r.name;
}

// Never waits for the answer: the tool can take a second, and the window must not freeze.
void GpuReader::AskNvidia() {
    if (idleAnswers_ >= kIdleAnswers) {
        idleAnswers_ = 0;
        skip_ = kIdlePause;
    }
    if (skip_ > 0) {
        --skip_;
        return;
    }
    static const QString program = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
    if (program.isEmpty() || smi_.state() != QProcess::NotRunning) return;
    smi_.start(program, {QStringLiteral("--query-gpu=pci.bus_id,utilization.gpu,memory.used,memory.total,"
                                        "temperature.gpu,power.draw,name"),
                         QStringLiteral("--format=csv,noheader,nounits")});
}

// Adds up one process's GPU time. A client opened twice reports the same counter twice, so each counts once.
double GpuReader::ProcessBusyNs(int pid, std::map<QString, double>& perCard) {
    const auto files = drmFiles_.find(pid);
    if (files == drmFiles_.end()) return 0;
    std::map<std::pair<QString, int>, quint64> clients;
    for (const QString& path : files->second)
        if (const auto u = ParseDrmFdinfo(ReadBytes(path))) clients[{u->pci, u->client}] = u->busyNs;
    quint64 total = 0;
    for (const auto& [id, ns] : clients) total += ns;
    const auto before = prevBusy_.find(pid);
    nextBusy_[pid] = total;
    const double used = before != prevBusy_.end() && total > before->second ? static_cast<double>(total - before->second) : 0;
    if (!clients.empty()) perCard[clients.begin()->first.first] += used;
    return used;
}

// Adds up the graphics time of each process, which also gives a load for cards that report none.
void GpuReader::SampleClients(double seconds, std::vector<ProcInfo>& procs) {
    // Looking through every open file is the slow part, so that happens only now and then.
    const bool scan = rescan_-- <= 0;
    if (scan) {
        rescan_ = kRescanEvery;
        drmFiles_.clear();
    }
    nextBusy_.clear();
    cardBusyNs_.clear();
    for (ProcInfo& p : procs) {
        const QString dir = roots_.proc + QStringLiteral("/%1/").arg(p.pid);
        if (scan && p.handles) {
            for (const QString& fd : ListNames(dir + QStringLiteral("fd")))
                if (QFileInfo(dir + QStringLiteral("fd/") + fd).symLinkTarget().contains(QLatin1String("/dev/dri/")))
                    drmFiles_[p.pid] << dir + QStringLiteral("fdinfo/") + fd;
        }
        const double ns = ProcessBusyNs(p.pid, cardBusyNs_);
        p.gpu = seconds > 0 ? std::min(100.0, ns / (seconds * 1e9) * 100.0) : 0;
    }
    for (auto& [pci, ns] : cardBusyNs_) ns = seconds > 0 ? ns / (seconds * 1e9) * 100.0 : 0;
    prevBusy_.swap(nextBusy_);
}

}  // namespace tw
