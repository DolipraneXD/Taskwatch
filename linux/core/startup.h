#pragma once
#include "files.h"

#include <vector>

namespace tw {

// A program that the desktop starts at login, from an autostart .desktop file.
struct StartupItem {
    // The .desktop file's name, which is also how a user's file replaces the system's.
    QString id, name, command, icon, source;
    // `applies` is false when the file names other desktops only.
    bool enabled = true, systemWide = false, applies = true;
};
// `user` is ~/.config/autostart and `system` the folders in /etc/xdg, most important first.
// `desktops` are the names of the running one, as in XDG_CURRENT_DESKTOP.
std::vector<StartupItem> ReadStartupItems(const QString& user, const QStringList& system, const QStringList& desktops = {});
// Turns an item on or off with a file in the user's own folder; the system's files are never changed.
bool SetStartupEnabled(const StartupItem& item, const QString& user, bool enabled);

// One value of the [Desktop Entry] group, or an empty string.
QString DesktopValue(const QByteArray& file, const QByteArray& key);
// The same file with one value of [Desktop Entry] set; every other line stays as it is.
QByteArray WithDesktopValue(const QByteArray& file, const QByteArray& key, const QByteArray& value);

}  // namespace tw
