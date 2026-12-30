#pragma once
#include "types.h"

#include <QByteArray>

namespace tw {

// Reads /proc/meminfo's text; sizes come out in bytes.
MemInfo ParseMemInfo(const QByteArray& text);

}  // namespace tw
