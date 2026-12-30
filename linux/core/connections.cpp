#include "connections.h"

#include <QFile>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cstring>
#include <map>
#include <unistd.h>
#include <unordered_map>

namespace tw {
namespace {

using Address = std::array<unsigned char, 16>;

// The kernel prints addresses as hexadecimal 32-bit words in the machine's own byte order.
std::optional<std::pair<Address, bool>> ParseAddress(const QByteArray& hex) {
    if (hex.size() != 8 && hex.size() != 32) return std::nullopt;
    Address a{};
    for (qsizetype i = 0; i < hex.size() / 8; ++i) {
        const quint32 word = hex.mid(i * 8, 8).toUInt(nullptr, 16);
        std::memcpy(a.data() + i * 4, &word, 4);
    }
    return std::pair{a, hex.size() == 32};
}

// ::ffff:1.2.3.4 is an IPv4 address in IPv6 clothing.
bool IsMapped(const Address& a) {
    static constexpr std::array<unsigned char, 12> prefix{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
    return std::equal(prefix.begin(), prefix.end(), a.begin());
}

struct Kind {
    bool any = false, loopback = false, local = false;
};

// Private ranges, link-local addresses and the carrier range 100.64.0.0/10 all count as the local network.
Kind Classify4(const unsigned char* a) {
    const bool local = a[0] == 10 || (a[0] == 172 && a[1] >= 16 && a[1] <= 31) || (a[0] == 192 && a[1] == 168) ||
                       (a[0] == 169 && a[1] == 254) || (a[0] == 100 && a[1] >= 64 && a[1] <= 127);
    return {(a[0] | a[1] | a[2] | a[3]) == 0, a[0] == 127, local};
}

// The same question for either kind of address. IPv6 has its own link-local and unique local ranges.
Kind Classify(const Address& a, bool v6) {
    if (!v6) return Classify4(a.data());
    if (IsMapped(a)) return Classify4(a.data() + 12);
    const bool zeros = std::all_of(a.begin(), a.end() - 1, [](unsigned char c) { return c == 0; });
    const bool local = (a[0] == 0xfe && (a[1] & 0xc0) == 0x80) || (a[0] & 0xfe) == 0xfc;
    return {zeros && a[15] == 0, zeros && a[15] == 1, local};
}

// The usual notation, such as 192.168.1.5 or fe80::1.
QString AddressText(const Address& a, bool v6) {
    char buffer[INET6_ADDRSTRLEN] = "";
    inet_ntop(v6 ? AF_INET6 : AF_INET, a.data(), buffer, sizeof(buffer));
    return QString::fromLatin1(buffer);
}

// The kernel's state numbers in plain words. All the ways of closing are one state to the user.
QString TcpState(int state) {
    static const std::map<int, QString> names{{1, QStringLiteral("Established")}, {2, QStringLiteral("Connecting")},
                                              {3, QStringLiteral("Accepting")},   {7, QStringLiteral("Closed")},
                                              {10, QStringLiteral("Listening")}};
    const auto it = names.find(state);
    return it == names.end() ? QStringLiteral("Closing") : it->second;
}

// Who can reach a port that waits for connections.
QString ListenerExposure(const Kind& k) {
    if (k.any) return QStringLiteral("All networks (public)");
    return k.loopback ? QStringLiteral("This PC only") : QStringLiteral("One network");
}

// How far away the other end of a connection is.
QString RemoteExposure(const Kind& k) {
    if (k.loopback) return QStringLiteral("This PC");
    return k.local ? QStringLiteral("Local network") : QStringLiteral("Internet");
}

// One line of the table. Returns nothing for lines that are cut off or written in another way.
std::optional<Connection> ParseSocket(const QByteArray& line, const QString& protocol) {
    const QList<QByteArray> f = Fields(line);
    if (f.size() < 10) return std::nullopt;
    const QList<QByteArray> local = f[1].split(':'), remote = f[2].split(':');
    const auto la = ParseAddress(local[0]), ra = ParseAddress(remote[0]);
    if (!la || !ra || local.size() != 2 || remote.size() != 2) return std::nullopt;
    Connection c;
    c.protocol = protocol;
    c.udp = protocol.startsWith(QLatin1String("UDP"));
    c.local = AddressText(la->first, la->second);
    c.localPort = local[1].toInt(nullptr, 16);
    c.remotePort = remote[1].toInt(nullptr, 16);
    c.inode = f[9].toULongLong();
    const Kind lk = Classify(la->first, la->second), rk = Classify(ra->first, ra->second);
    const int state = f[3].toInt(nullptr, 16);
    c.listening = !c.udp && state == 10;
    c.connected = !c.udp && state == 1;
    const bool open = c.remotePort == 0;
    if (!c.udp) c.state = TcpState(state);
    if (!open) c.remote = AddressText(ra->first, ra->second);
    c.exposure = open ? ListenerExposure(lk) : RemoteExposure(rk);
    c.publicListener = c.listening && lk.any;
    return c;
}

struct Owner {
    int pid = 0;
    QString name;
};

// The text of a link as it is. (QFileInfo::readSymLink does the same, but only from Qt 6.6.)
QByteArray LinkText(const QString& path) {
    // Long enough for "socket:[number]"; other links may be cut off, because they aren't needed.
    std::array<char, 64> text{};
    const ssize_t n = readlink(QFile::encodeName(path).constData(), text.data(), text.size());
    return n > 0 ? QByteArray(text.data(), n) : QByteArray();
}

// Maps each socket to its process by looking through every open file. Other users' files stay hidden.
std::unordered_map<quint64, Owner> SocketOwners(const Roots& roots) {
    static const QByteArray prefix = "socket:[";
    std::unordered_map<quint64, Owner> owners;
    for (const QString& pid : ListNames(roots.proc)) {
        if (!pid.at(0).isDigit()) continue;
        const QString dir = roots.proc + QLatin1Char('/') + pid;
        for (const QString& fd : ListNames(dir + QStringLiteral("/fd"))) {
            // The link's text is "socket:[12345]"; it names no real file.
            const QByteArray target = LinkText(dir + QStringLiteral("/fd/") + fd);
            if (!target.startsWith(prefix)) continue;
            const quint64 inode = target.mid(prefix.size()).chopped(1).toULongLong();
            owners.emplace(inode, Owner{pid.toInt(), ReadText(dir + QStringLiteral("/comm"))});
        }
    }
    return owners;
}

}  // namespace

// The same layout serves TCP and UDP; only the state column means something else.
std::vector<Connection> ParseSocketTable(const QByteArray& text, const QString& protocol) {
    std::vector<Connection> out;
    const QList<QByteArray> lines = text.split('\n');
    // The first line holds the column names.
    for (qsizetype i = 1; i < lines.size(); ++i)
        if (auto c = ParseSocket(lines[i], protocol)) out.push_back(std::move(*c));
    return out;
}

// IPv4 and IPv6 live in separate files, so four tables make up the whole list.
std::vector<Connection> ReadConnections(const Roots& roots) {
    const auto owners = SocketOwners(roots);
    std::vector<Connection> out;
    const std::pair<const char*, const char*> tables[] = {{"tcp", "TCP"}, {"tcp6", "TCPv6"}, {"udp", "UDP"}, {"udp6", "UDPv6"}};
    for (const auto& [file, protocol] : tables) {
        for (Connection& c : ParseSocketTable(ReadBytes(roots.proc + QStringLiteral("/net/") + QLatin1String(file)), QLatin1String(protocol))) {
            const auto it = owners.find(c.inode);
            if (it != owners.end()) {
                c.pid = it->second.pid;
                c.process = it->second.name;
            }
            out.push_back(std::move(c));
        }
    }
    return out;
}

}  // namespace tw
