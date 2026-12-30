#include "processes.h"

#include <QFileInfo>

#include <cerrno>
#include <csignal>
#include <pwd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace tw {
namespace {

constexpr int kKernelThreadFlag = 0x00200000;

// Memory that belongs to this process alone. Shared libraries would be counted once per program.
double PrivateBytes(const QString& dir) {
    const QList<QByteArray> f = Fields(ReadBytes(dir + QStringLiteral("/statm")));
    if (f.size() < 3) return 0;
    // Resident minus shared: what ending the process would give back.
    return std::max(0.0, f[1].toDouble() - f[2].toDouble()) * static_cast<double>(sysconf(_SC_PAGESIZE));
}

// Bytes read from and written to drives. Nothing for other users' processes.
std::optional<quint64> IoBytes(const QString& dir) {
    const QByteArray text = ReadBytes(dir + QStringLiteral("/io"));
    if (text.isEmpty()) return std::nullopt;
    quint64 sum = 0;
    for (const QByteArray& line : text.split('\n'))
        if (line.startsWith("read_bytes:") || line.startsWith("write_bytes:"))
            sum += line.mid(line.indexOf(':') + 1).trimmed().toULongLong();
    return sum;
}

// Since Linux 6.2 the size of the fd folder is the number of open files.
std::optional<int> OpenFiles(const QString& dir) {
    const QString fd = dir + QStringLiteral("/fd");
    struct stat st{};
    if (access(fd.toUtf8().constData(), R_OK) != 0 || stat(fd.toUtf8().constData(), &st) != 0) return std::nullopt;
    return st.st_size > 0 ? static_cast<int>(st.st_size) : static_cast<int>(ListNames(fd).size());
}

// The kernel cuts names at 15 characters; the program file has the rest.
QString FullName(const QString& comm, const QString& path) {
    const QString file = path.section(QLatin1Char('/'), -1);
    return comm.size() >= 15 && file.startsWith(comm) ? file : comm;
}

// A handle on exactly this process, or -1 with errno set when it has gone or its pid was reused.
int OpenSameProcess(int pid, quint64 started) {
    const int fd = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
    if (fd < 0) return -1;
    const auto stat = ParseProcStat(ReadBytes(QStringLiteral("/proc/%1/stat").arg(pid)));
    if (stat && stat->started == started) return fd;
    close(fd);
    errno = ESRCH;
    return -1;
}

}  // namespace

// The name stands in brackets and may itself contain brackets and spaces, so the last one counts.
std::optional<ProcStat> ParseProcStat(const QByteArray& text) {
    // The name may hold spaces and brackets, so the fields start after the last bracket.
    const qsizetype open = text.indexOf('('), end = text.lastIndexOf(')');
    if (open < 0 || end < open) return std::nullopt;
    const QList<QByteArray> f = Fields(text.mid(end + 1));
    if (f.size() < 20) return std::nullopt;
    ProcStat s;
    s.name = QString::fromUtf8(text.mid(open + 1, end - open - 1));
    s.state = f[0].at(0);
    s.ppid = f[1].toInt();
    s.kernelThread = (f[6].toUInt() & kKernelThreadFlag) != 0;
    s.cpuTicks = f[11].toULongLong() + f[12].toULongLong();
    s.nice = f[16].toInt();
    s.threads = f[17].toInt();
    s.started = f[19].toULongLong();
    return s;
}

// Processes may end while they are read; those are left out.
std::vector<ProcInfo> ProcessReader::Sample(quint64 totalTicks, double seconds) {
    const double span = prevTotal_ && totalTicks > prevTotal_ ? static_cast<double>(totalTicks - prevTotal_) : 0;
    std::vector<ProcInfo> out;
    next_.clear();
    for (const QString& name : ListNames(roots_.proc)) {
        if (!name.at(0).isDigit()) continue;
        if (auto p = ReadOne(name, span, seconds)) out.push_back(std::move(*p));
    }
    prev_.swap(next_);
    prevTotal_ = totalTicks;
    return out;
}

// Reads the parts that change every time, and asks for the rest only when the process is new.
std::optional<ProcInfo> ProcessReader::ReadOne(const QString& pid, double tickSpan, double seconds) {
    const QString dir = roots_.proc + QLatin1Char('/') + pid;
    const auto stat = ParseProcStat(ReadBytes(dir + QStringLiteral("/stat")));
    // It may have ended since the folder was listed.
    if (!stat) return std::nullopt;
    ProcInfo p;
    p.pid = pid.toInt();
    const auto it = prev_.find(p.pid);
    const bool known = it != prev_.end() && it->second.started == stat->started;
    Prev entry = known ? it->second : Prev{};
    if (!known) Identify(dir, *stat, entry);

    const auto io = IoBytes(dir);
    if (known && tickSpan > 0 && stat->cpuTicks > entry.ticks)
        p.cpu = static_cast<double>(stat->cpuTicks - entry.ticks) / tickSpan * 100.0;
    if (io) p.io = known && seconds > 0 && *io > entry.ioBytes ? static_cast<double>(*io - entry.ioBytes) / seconds : 0.0;
    entry.started = p.started = stat->started;
    entry.ticks = stat->cpuTicks;
    entry.ioBytes = io.value_or(0);

    p.path = entry.path;
    p.command = entry.command;
    p.uid = entry.uid;
    p.user = UserName(entry.uid);
    p.name = FullName(stat->name, entry.path);
    p.state = stat->state;
    p.ppid = stat->ppid;
    p.nice = stat->nice;
    p.threads = stat->threads;
    p.kernelThread = stat->kernelThread;
    p.memory = PrivateBytes(dir);
    p.handles = OpenFiles(dir);
    next_[p.pid] = std::move(entry);
    return p;
}

// The parts that stay the same for a process's whole life are read once.
void ProcessReader::Identify(const QString& dir, const ProcStat& stat, Prev& entry) const {
    struct stat st{};
    if (::stat(dir.toUtf8().constData(), &st) == 0) entry.uid = st.st_uid;
    entry.path = QFileInfo(dir + QStringLiteral("/exe")).symLinkTarget();
    entry.command = QString::fromUtf8(ReadBytes(dir + QStringLiteral("/cmdline")).replace('\0', ' ')).trimmed();
    if (entry.command.isEmpty()) entry.command = QLatin1Char('[') + stat.name + QLatin1Char(']');
}

// Remembered, because the lookup may reach out to a directory service.
QString ProcessReader::UserName(uint uid) {
    const auto it = users_.find(uid);
    if (it != users_.end()) return it->second;
    const passwd* pw = getpwuid(uid);
    return users_[uid] = pw ? QString::fromUtf8(pw->pw_name) : QString::number(uid);
}

// The kernel counts from the start of the PC, so that moment is added.
qint64 StartTimeMs(const Roots& roots, quint64 startedTicks) {
    qint64 boot = 0;
    for (const QByteArray& line : ReadBytes(roots.proc + QStringLiteral("/stat")).split('\n'))
        if (line.startsWith("btime ")) boot = line.mid(6).toLongLong();
    return boot * 1000 + static_cast<qint64>(startedTicks) * 1000 / sysconf(_SC_CLK_TCK);
}

// The process is held open first, so its number can't pass to another program in between.
int SignalProcess(int pid, quint64 started, int signal) {
    const int fd = OpenSameProcess(pid, started);
    if (fd < 0) return errno;
    const int err = syscall(SYS_pidfd_send_signal, fd, signal, nullptr, 0) == 0 ? 0 : errno;
    close(fd);
    return err;
}

// Normal users may only make a program nicer, and never take it back.
int SetNice(int pid, quint64 started, int nice) {
    const int fd = OpenSameProcess(pid, started);
    if (fd < 0) return errno;
    const int err = setpriority(PRIO_PROCESS, static_cast<id_t>(pid), nice) == 0 ? 0 : errno;
    close(fd);
    return err;
}

// Ending one of these would stop the PC or close the whole session.
bool IsCriticalProcess(const ProcInfo& p) {
    return p.pid == 1 || p.kernelThread || p.name == QLatin1String("systemd") ||
           p.name == QLatin1String("dbus-broker") || p.name == QLatin1String("dbus-daemon");
}

}  // namespace tw
