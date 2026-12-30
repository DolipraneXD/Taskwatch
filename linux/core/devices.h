#pragma once
#include "files.h"
#include "types.h"

#include <map>

namespace tw {

// Running totals of one disk or network adapter, straight from the kernel.
struct DiskCounters {
    quint64 reads = 0, readBytes = 0, writes = 0, writeBytes = 0, busyMs = 0, waitMs = 0;
};
struct NetCounters {
    quint64 received = 0, sent = 0;
};
// Counters per disk since the PC started.
std::map<QString, DiskCounters> ParseDiskStats(const QByteArray& text);
// Counters per network adapter since the PC started.
std::map<QString, NetCounters> ParseNetDev(const QByteArray& text);

// Turns the kernel's running totals into rates and keeps each device's history.
class DeviceReader {
public:
    explicit DeviceReader(Roots roots) : roots_(std::move(roots)) {}
    // `seconds` is the time since the previous call; the first call only takes the starting point.
    void Sample(double seconds, std::vector<Device>& disks, std::vector<Device>& nets, SystemStats& stats);

private:
    // Updates the disks' speeds and activity.
    void SampleDisks(double seconds, std::vector<Device>& disks, SystemStats& stats);
    // Updates the adapters' speeds and link rates.
    void SampleNets(double seconds, std::vector<Device>& nets, SystemStats& stats);
    Roots roots_;
    std::map<QString, DiskCounters> prevDisks_;
    std::map<QString, NetCounters> prevNets_;
};

// Finds a device by key, adding it when it is new.
Device& DeviceFor(std::vector<Device>& list, const QString& key);
// Forgets devices whose key is not in `present`, such as an unplugged drive.
void DropMissing(std::vector<Device>& list, const QStringList& present);

}  // namespace tw
