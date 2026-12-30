#include "sysinfo.h"

#include "format.h"

#include <QDateTime>
#include <QLocale>

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <memory>
#include <net/if.h>
#include <sys/utsname.h>

namespace tw {
namespace {

// Values may stand in quotes.
QString OsReleaseValue(const QByteArray& text, const QByteArray& key) {
    for (const QByteArray& line : text.split('\n'))
        if (line.startsWith(key + '=')) return QString::fromUtf8(line.mid(key.size() + 1)).remove(QLatin1Char('"'));
    return {};
}

// The firmware offers this as a small file to PCs that started in UEFI mode.
QString SecureBoot(const Roots& roots) {
    const QString dir = roots.sys + QStringLiteral("/firmware/efi");
    if (ListNames(dir).isEmpty()) return QStringLiteral("Not available (BIOS mode)");
    // Four bytes of attributes, then the value.
    const QByteArray v = ReadBytes(dir + QStringLiteral("/efivars/SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c"));
    if (v.size() < 5) return QStringLiteral("Unknown");
    return v.at(4) == 1 ? QStringLiteral("On") : QStringLiteral("Off");
}

// The system, its kernel and when it started.
InfoCard OsCard(const Sampler& s) {
    const QByteArray release = ReadBytes(QStringLiteral("/etc/os-release"));
    utsname u{};
    uname(&u);
    const QDateTime boot = QDateTime::currentDateTime().addMSecs(-static_cast<qint64>(s.Stats().uptimeMs));
    return {QStringLiteral("Operating system"),
            {{QStringLiteral("Name"), OsReleaseValue(release, "PRETTY_NAME")},
             {QStringLiteral("Kernel"), QString::fromLocal8Bit(u.release)},
             {QStringLiteral("Architecture"), QString::fromLocal8Bit(u.machine)},
             {QStringLiteral("Desktop"), qEnvironmentVariable("XDG_CURRENT_DESKTOP") + QStringLiteral(" (") + qEnvironmentVariable("XDG_SESSION_TYPE") + QLatin1Char(')')},
             {QStringLiteral("Last boot"), QLocale::c().toString(boot, QStringLiteral("yyyy-MM-dd HH:mm"))},
             {QStringLiteral("Up time"), FormatDuration(s.Stats().uptimeMs)}}};
}

// What the maker wrote into the firmware. Home-built PCs often leave these fields empty.
InfoCard ComputerCard(const Sampler& s) {
    const auto dmi = [&](const char* name) { return ReadText(s.Root().sys + QStringLiteral("/class/dmi/id/") + QLatin1String(name)); };
    utsname u{};
    uname(&u);
    return {QStringLiteral("Computer"),
            {{QStringLiteral("Name"), QString::fromLocal8Bit(u.nodename)},
             {QStringLiteral("Maker"), dmi("sys_vendor")},
             {QStringLiteral("Model"), dmi("product_name")},
             {QStringLiteral("Mainboard"), dmi("board_vendor") + QLatin1Char(' ') + dmi("board_name")},
             {QStringLiteral("Firmware"), QStringLiteral("%1 %2 (%3)").arg(dmi("bios_vendor"), dmi("bios_version"), dmi("bios_date"))},
             {QStringLiteral("Secure Boot"), SecureBoot(s.Root())}}};
}

// Intel calls the feature vmx and AMD svm.
QString Virtualization(const CpuInfo& cpu) {
    if (cpu.flags.contains(QLatin1String("hypervisor"))) return QStringLiteral("This is a virtual machine");
    const bool able = cpu.flags.contains(QLatin1String("vmx")) || cpu.flags.contains(QLatin1String("svm"));
    return able ? QStringLiteral("Supported") : QStringLiteral("Not available");
}

// The processor with its caches.
InfoCard CpuCard(const Sampler& s) {
    const CpuInfo& c = s.Cpu();
    InfoCard card{QStringLiteral("Processor"),
                  {{QStringLiteral("Name"), c.name},
                   {QStringLiteral("Cores / threads"), QStringLiteral("%1 / %2").arg(c.cores).arg(c.threads)},
                   {QStringLiteral("Clock range"), FormatMHz(c.minMHz) + QStringLiteral(" to ") + FormatMHz(c.maxMHz)},
                   {QStringLiteral("Virtualization"), Virtualization(c)},
                   {QStringLiteral("Microcode"), c.microcode}}};
    for (const auto& [name, size] : c.caches) card.facts.emplace_back(name + QStringLiteral(" cache"), FormatBytes(size));
    return card;
}

// Sizes only.
InfoCard MemoryCard(const Sampler& s) {
    const MemInfo& m = s.Stats().mem;
    // The modules' makers and speeds are only in tables that root can read.
    return {QStringLiteral("Memory"), {{QStringLiteral("Usable"), FormatBytes(m.total)}, {QStringLiteral("Swap"), FormatBytes(m.swapTotal)}}};
}

// One line per card.
InfoCard GpuCard(const Sampler& s) {
    InfoCard card{QStringLiteral("Graphics"), {}};
    for (const Device& g : s.gpus) card.facts.emplace_back(g.label, g.detail);
    return card;
}

// Model, size and kind of each drive.
InfoCard StorageCard(const Sampler& s) {
    InfoCard card{QStringLiteral("Storage"), {}};
    for (const Device& d : s.disks) {
        const QString dir = s.Root().sys + QStringLiteral("/block/") + d.key;
        const double size = ReadNumber(dir + QStringLiteral("/size")).value_or(0) * 512;
        const bool spins = ReadNumber(dir + QStringLiteral("/queue/rotational")).value_or(0) > 0;
        card.facts.emplace_back(d.label, QStringLiteral("%1, %2 %3").arg(d.detail, FormatBytes(size), spins ? QStringLiteral("HDD") : QStringLiteral("SSD")));
    }
    return card;
}

// IPv4 and IPv6 keep the address in different places of the structure.
QString AddressText(const sockaddr* a) {
    char buffer[INET6_ADDRSTRLEN] = "";
    const void* at = a->sa_family == AF_INET ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(a)->sin_addr)
                                             : static_cast<const void*>(&reinterpret_cast<const sockaddr_in6*>(a)->sin6_addr);
    inet_ntop(a->sa_family, at, buffer, sizeof(buffer));
    return QString::fromLatin1(buffer);
}

// Every adapter with an address, followed by the hardware addresses.
InfoCard NetworkCard(const Sampler& s) {
    InfoCard card{QStringLiteral("Network"), {}};
    ifaddrs* first = nullptr;
    if (getifaddrs(&first) != 0) return card;
    const std::unique_ptr<ifaddrs, decltype(&freeifaddrs)> list(first, &freeifaddrs);
    std::map<QString, QStringList> addresses;
    for (const ifaddrs* i = first; i; i = i->ifa_next) {
        const bool ip = i->ifa_addr && (i->ifa_addr->sa_family == AF_INET || i->ifa_addr->sa_family == AF_INET6);
        if (ip && !(i->ifa_flags & IFF_LOOPBACK)) addresses[QString::fromLocal8Bit(i->ifa_name)] << AddressText(i->ifa_addr);
    }
    for (const auto& [name, list4and6] : addresses) card.facts.emplace_back(name, list4and6.join(QStringLiteral(", ")));
    for (const auto& [name, unused] : addresses)
        card.facts.emplace_back(name + QStringLiteral(" MAC"), ReadText(s.Root().sys + QStringLiteral("/class/net/%1/address").arg(name)));
    return card;
}

}  // namespace

// A search in the text is fast enough here, and saves keeping 40,000 names in memory.
QString PciName(const QByteArray& ids, const QString& vendor, const QString& device) {
    // Vendors start a line, and their devices follow, each after one tab.
    const QByteArray v = '\n' + vendor.toLatin1() + "  ", d = "\n\t" + device.toLatin1() + "  ";
    const qsizetype start = vendor.isEmpty() ? -1 : ids.indexOf(v);
    const qsizetype at = start < 0 || device.isEmpty() ? -1 : ids.indexOf(d, start);
    if (at < 0) return {};
    // Make sure no other vendor's line lies in between.
    for (qsizetype line = ids.indexOf('\n', start + 1); line >= 0 && line < at; line = ids.indexOf('\n', line + 1))
        if (line + 1 < ids.size() && ids.at(line + 1) != '\t' && ids.at(line + 1) != '#') return {};
    const qsizetype from = at + d.size();
    return QString::fromUtf8(ids.mid(from, ids.indexOf('\n', from) - from)).trimmed();
}

// The list is in one of two places, depending on the distribution.
QString GpuName(const QString& deviceDir) {
    static const QByteArray ids = [] {
        const QByteArray text = ReadBytes(QStringLiteral("/usr/share/hwdata/pci.ids"));
        return text.isEmpty() ? ReadBytes(QStringLiteral("/usr/share/misc/pci.ids")) : text;
    }();
    // The files hold "0x10de"; the list has no prefix.
    return PciName(ids, ReadText(deviceDir + QStringLiteral("/vendor")).mid(2), ReadText(deviceDir + QStringLiteral("/device")).mid(2));
}

// In the order the page shows the cards.
std::vector<InfoCard> ReadSystemInfo(const Sampler& s) {
    return {OsCard(s), ComputerCard(s), CpuCard(s), MemoryCard(s), GpuCard(s), StorageCard(s), NetworkCard(s)};
}

}  // namespace tw
