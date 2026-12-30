#include "memory.h"

#include "files.h"

#include <map>

namespace tw {

// The file counts in units of 1024 bytes although it writes "kB".
MemInfo ParseMemInfo(const QByteArray& text) {
    MemInfo m;
    const std::map<QByteArray, double*> wanted{
        {"MemTotal:", &m.total},      {"MemAvailable:", &m.available},   {"MemFree:", &m.free},
        {"Buffers:", &m.buffers},     {"Cached:", &m.cached},            {"Slab:", &m.slab},
        {"Dirty:", &m.dirty},         {"SwapTotal:", &m.swapTotal},      {"SwapFree:", &m.swapFree},
        {"Committed_AS:", &m.committed}, {"CommitLimit:", &m.commitLimit}};
    for (const QByteArray& line : text.split('\n')) {
        const QList<QByteArray> f = Fields(line);
        const auto it = f.size() >= 2 ? wanted.find(f[0]) : wanted.end();
        if (it != wanted.end()) *it->second = f[1].toDouble() * 1024.0;
    }
    return m;
}

}  // namespace tw
