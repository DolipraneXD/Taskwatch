#pragma once
#include <QByteArray>
#include <QString>

#include <optional>
#include <vector>

namespace tw {

struct Event {
    qint64 timeMs = 0;
    // "App crash", "Service failure" and so on; `source` is the program or part of the system.
    QString kind, source, summary, explanation, details;
};
struct EventList {
    std::vector<Event> events;
    QString error;
    // True when the journal held more than Taskwatch reads.
    bool cut = false;
};
// Crashes and problems of the last `days` days (0: all), newest first. Slow: call it on another thread.
EventList ReadEvents(int days);

// One line of `journalctl -o json`, when it describes something worth showing.
std::optional<Event> ParseJournalLine(const QByteArray& json);
// Starts that ended without a shutdown or restart being asked for: a crash, a power cut or a held power button.
std::vector<Event> UncleanBoots(const QByteArray& bootsJson, const QByteArray& shutdownLines);
// The text file for asking others for help.
QString EventReport(const std::vector<Event>& events);

}  // namespace tw
