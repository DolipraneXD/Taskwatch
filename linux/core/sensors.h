#pragma once
#include "files.h"
#include "types.h"

namespace tw {

// One reading from the kernel's hardware monitors. Units: °C, RPM, V, W or A.
struct SensorReading {
    QString key, chip, device, name, unit;
    double value = 0, warning = 0, critical = 0;
};
// Every readable value under /sys/class/hwmon. Keys use the chip and its device, because hwmon numbers change at boot.
std::vector<SensorReading> ReadSensors(const Roots& roots);
// "Motherboard / CPU", "Disk", "GPU", "Battery" or "Other".
QString SensorKind(const QString& chip);

// Keeps the history of the temperature readings.
void UpdateTemperatures(std::vector<TempSensor>& list, const std::vector<SensorReading>& readings);

}  // namespace tw
