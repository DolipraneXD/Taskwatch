#pragma once
#include <QByteArray>
#include <QString>

namespace tw {

enum ThemeChoice { ThemeSystem, ThemeLight, ThemeDark };

// The user's choices, kept in ~/.config/Taskwatch/Taskwatch.conf.
struct Settings {
    int intervalMs = 1000;
    bool perCore = false, treeView = false;
    int defaultPage = 0;
    int theme = ThemeDark;
    // Skin file name without its extension; empty for the built-in look.
    QString skin;
    bool trayIcon = true, hideWhenMinimized = false;
    bool tempAlerts = true;
    bool batteryLowAlert = true, batteryFullAlert = false;
    int batteryLowPercent = 20, batteryFullPercent = 80;
    // Whole-PC power estimate: the parts no sensor covers, and the power supply's efficiency.
    int restOfPcW = 40, psuEfficiency = 88;
    QByteArray geometry;
    // Reads the file; missing values keep their defaults.
    void Load();
    // Writes every value.
    void Save() const;
};
extern Settings g_settings;

// A file in ~/.local/share/Taskwatch, creating the folder if needed.
QString AppDataFile(const QString& name);

}  // namespace tw
