#include "startup.h"

#include <QDir>
#include <QSaveFile>

#include <algorithm>
#include <map>

namespace tw {
namespace {

const QByteArray kGroup = "[Desktop Entry]";
const QString kPattern = QStringLiteral("*.desktop");

// Spaces around the "=" are allowed, and "Name[de]" is a different key than "Name".
bool IsKeyLine(const QByteArray& line, const QByteArray& key) {
    const qsizetype equals = line.indexOf('=');
    return equals > 0 && line.left(equals).trimmed() == key;
}

// Some entries are meant for certain desktops only, and the file says which.
bool Applies(const QByteArray& file, const QStringList& desktops) {
    const auto names = [&](const char* key) { return DesktopValue(file, key).split(QLatin1Char(';'), Qt::SkipEmptyParts); };
    const auto running = [&](const QString& d) { return desktops.contains(d, Qt::CaseInsensitive); };
    const QStringList only = names("OnlyShowIn"), never = names("NotShowIn");
    if (std::any_of(never.begin(), never.end(), running)) return false;
    return only.isEmpty() || std::any_of(only.begin(), only.end(), running);
}

// Both ways of turning an entry off count: the standard one and GNOME's own.
StartupItem ReadItem(const QString& folder, const QString& id, bool systemWide, const QStringList& desktops) {
    StartupItem item;
    item.id = id;
    item.source = folder + QLatin1Char('/') + id;
    item.systemWide = systemWide;
    const QByteArray file = ReadBytes(item.source);
    item.name = DesktopValue(file, "Name");
    if (item.name.isEmpty()) item.name = id.chopped(8);
    item.command = DesktopValue(file, "Exec");
    item.icon = DesktopValue(file, "Icon");
    item.enabled = DesktopValue(file, "Hidden") != QLatin1String("true") &&
                   DesktopValue(file, "X-GNOME-Autostart-enabled") != QLatin1String("false");
    item.applies = Applies(file, desktops);
    return item;
}

}  // namespace

// Other groups of the file, such as actions, may use the same keys and are passed over.
QString DesktopValue(const QByteArray& file, const QByteArray& key) {
    bool inside = false;
    for (const QByteArray& line : file.split('\n')) {
        if (line.startsWith('[')) inside = line.trimmed() == kGroup;
        if (inside && IsKeyLine(line, key)) return QString::fromUtf8(line.mid(line.indexOf('=') + 1)).trimmed();
    }
    return {};
}

// Removes the old line and puts the new one at the top of the group.
QByteArray WithDesktopValue(const QByteArray& file, const QByteArray& key, const QByteArray& value) {
    QList<QByteArray> out;
    bool inside = false;
    for (const QByteArray& line : file.split('\n')) {
        if (line.startsWith('[')) inside = line.trimmed() == kGroup;
        if (inside && IsKeyLine(line, key)) continue;
        out << line;
        if (line.trimmed() == kGroup) out << key + '=' + value;
    }
    return out.join('\n');
}

// A user's file with the same name hides the system's file completely, as the standard says.
std::vector<StartupItem> ReadStartupItems(const QString& user, const QStringList& system, const QStringList& desktops) {
    std::map<QString, StartupItem> items;
    // The first folder that has a file wins, so the user's folder goes first.
    for (const QString& id : QDir(user).entryList({kPattern}, QDir::Files)) items.emplace(id, ReadItem(user, id, false, desktops));
    for (const QString& folder : system)
        for (const QString& id : QDir(folder).entryList({kPattern}, QDir::Files)) items.emplace(id, ReadItem(folder, id, true, desktops));
    std::vector<StartupItem> out;
    for (auto& [id, item] : items) out.push_back(std::move(item));
    return out;
}

// For a program of the system this makes a copy in the user's folder, which then takes its place.
bool SetStartupEnabled(const StartupItem& item, const QString& user, bool enabled) {
    QByteArray file = ReadBytes(item.source);
    if (file.isEmpty() || !QDir().mkpath(user)) return false;
    file = WithDesktopValue(file, "Hidden", enabled ? "false" : "true");
    if (!DesktopValue(file, "X-GNOME-Autostart-enabled").isEmpty())
        file = WithDesktopValue(file, "X-GNOME-Autostart-enabled", enabled ? "true" : "false");
    // QSaveFile replaces the old file in one step, so a full disk can't leave half a file behind.
    QSaveFile f(user + QLatin1Char('/') + item.id);
    return f.open(QIODevice::WriteOnly) && f.write(file) == file.size() && f.commit();
}

}  // namespace tw
