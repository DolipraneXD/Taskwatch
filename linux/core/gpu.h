#pragma once
#include "files.h"
#include "types.h"

#include <QObject>
#include <QProcess>

#include <map>

namespace tw {

// One line of nvidia-smi's CSV output.
struct NvidiaReading {
    double load = 0, memoryUsed = 0, memoryTotal = 0, celsius = 0, powerW = 0;
    QString name;
};
// Keyed by PCI address in the kernel's form, such as "0000:01:00.0".
std::map<QString, NvidiaReading> ParseNvidiaSmi(const QByteArray& csv);

// Busy nanoseconds of each GPU client in one fdinfo file: PCI address, client id and time.
struct DrmUsage {
    QString pci;
    int client = -1;
    quint64 busyNs = 0;
};
// Reads one /proc/<pid>/fdinfo file; empty when it isn't a graphics file.
std::optional<DrmUsage> ParseDrmFdinfo(const QByteArray& text);

// Reads every graphics card. NVIDIA cards are asked through nvidia-smi in the background; the rest through /sys.
class GpuReader : public QObject {
    Q_OBJECT
public:
    explicit GpuReader(Roots roots, QObject* parent = nullptr);
    // Also fills in each process's GPU share, for the processes the user may look at.
    void Sample(double seconds, std::vector<Device>& gpus, std::vector<ProcInfo>& procs);

private:
    struct Card {
        QString pci, dir, driver, name;
    };
    // Fills the list of cards.
    void FindCards();
    // Works out the graphics load per process.
    void SampleClients(double seconds, std::vector<ProcInfo>& procs);
    // Graphics time that one process has used on all cards together.
    double ProcessBusyNs(int pid, std::map<QString, double>& perCard);
    // Load, memory, temperature, fan and power from /sys.
    void FillFromSys(const Card& card, Device& d) const;
    // The same values from the latest answer of nvidia-smi.
    void FillFromNvidia(const Card& card, Device& d);
    // Starts nvidia-smi in the background unless it is still running.
    void AskNvidia();

    Roots roots_;
    std::vector<Card> cards_;
    QProcess smi_;
    std::map<QString, NvidiaReading> nvidia_;
    int idleAnswers_ = 0, skip_ = 0;
    std::map<int, quint64> prevBusy_, nextBusy_;
    std::map<QString, double> cardBusyNs_;
    std::map<int, QStringList> drmFiles_;
    int rescan_ = 0;
};

}  // namespace tw
