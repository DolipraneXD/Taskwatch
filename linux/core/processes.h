#pragma once
#include "files.h"
#include "types.h"

#include <unordered_map>

namespace tw {

// The fields of /proc/<pid>/stat that Taskwatch uses.
struct ProcStat {
    QString name;
    char state = '?';
    int ppid = 0, nice = 0, threads = 0;
    quint64 cpuTicks = 0, started = 0;
    bool kernelThread = false;
};
// Reads the text of /proc/<pid>/stat.
std::optional<ProcStat> ParseProcStat(const QByteArray& text);

class ProcessReader {
public:
    explicit ProcessReader(Roots roots) : roots_(std::move(roots)) {}
    // `totalTicks` is the whole machine's CPU time from /proc/stat, so 100 % means every processor is busy.
    std::vector<ProcInfo> Sample(quint64 totalTicks, double seconds);

private:
    struct Prev {
        quint64 started = 0, ticks = 0, ioBytes = 0;
        QString path, command;
        uint uid = 0;
    };
    // One process, or nothing when it ended in the meantime.
    std::optional<ProcInfo> ReadOne(const QString& pid, double tickSpan, double seconds);
    // Looks up what stays the same for a process: its program, command line and owner.
    void Identify(const QString& dir, const ProcStat& stat, Prev& entry) const;
    // The user's name, or the number when there is no name.
    QString UserName(uint uid);

    Roots roots_;
    quint64 prevTotal_ = 0;
    std::unordered_map<int, Prev> prev_, next_;
    std::unordered_map<uint, QString> users_;
};

// When a process started, in milliseconds since 1970.
qint64 StartTimeMs(const Roots& roots, quint64 startedTicks);

// Actions. Each one checks the start time again, so a reused pid is never touched. The result is an errno, 0 for success.
int SignalProcess(int pid, quint64 started, int signal);
// -20 is the most urgent and 19 the least.
int SetNice(int pid, quint64 started, int nice);
// True for processes the session can't live without: init, and anything the kernel runs itself.
bool IsCriticalProcess(const ProcInfo& p);

}  // namespace tw
