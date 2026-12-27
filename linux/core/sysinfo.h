#pragma once
#include "sampler.h"

namespace tw {

struct InfoCard {
    QString title;
    std::vector<std::pair<QString, QString>> facts;
};
// Everything on the System Info page except the displays, which only the window system knows.
std::vector<InfoCard> ReadSystemInfo(const Sampler& s);
// A PCI device's name, such as "GA107M [GeForce RTX 3050 Mobile]", from the system's own list. Empty when unknown.
QString PciName(const QByteArray& idsFile, const QString& vendor, const QString& device);
// The name of a graphics card by its /sys folder.
QString GpuName(const QString& deviceDir);

}  // namespace tw
