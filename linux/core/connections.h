#pragma once
#include "files.h"

#include <vector>

namespace tw {

struct Connection {
    // pid 0 means the owner is another user's process, which Linux doesn't show.
    int pid = 0;
    QString process, protocol, local, remote, state, exposure;
    int localPort = 0, remotePort = 0;
    bool listening = false, connected = false, udp = false, publicListener = false;
    quint64 inode = 0;
};
// Reads one of /proc/net/tcp, tcp6, udp and udp6.
std::vector<Connection> ParseSocketTable(const QByteArray& text, const QString& protocol);
// Every socket with the process that owns it. Slow enough to belong on another thread.
std::vector<Connection> ReadConnections(const Roots& roots);

}  // namespace tw
