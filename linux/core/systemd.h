#pragma once
#include <QString>

#include <vector>

namespace tw {

struct Service {
    QString unit, description, status, startup;
    int pid = 0;
    bool running = false, failed = false;
};
struct Session {
    QString id, user, seat, state, type;
    uint uid = 0;
    // Since when nobody touched the PC in this session; 0 while in use or unknown.
    qint64 idleSinceMs = 0;
    bool active = false, remote = false;
};
// A list, or the reason there is none.
template <class T>
struct Listing {
    std::vector<T> items;
    QString error;
};

// These ask systemd over D-Bus and may take a while, so call them on another thread.
Listing<Service> ReadServices();
// The people who are signed in.
Listing<Session> ReadSessions();
// The user's own services that start at login.
Listing<Service> ReadUserStartupServices();

// Changes. Each returns an empty string, or what went wrong. The system may ask the user for a password first.
// `verb` is StartUnit, StopUnit or RestartUnit.
QString ChangeService(const QString& verb, const QString& unit);
// Running services that systemd stops together with this one.
QStringList RunningDependents(const QString& unit);
// True for services that take the whole desktop session down with them.
bool EndsSession(const QString& unit);
// Closes every program of that session.
QString EndSession(const QString& id);
// Decides whether one of the user's services starts at login.
QString SetUserServiceEnabled(const QString& unit, bool enabled);

// "enabled" -> "Automatic" and so on.
QString StartupText(const QString& unitFileState);
// "active" and "running" become "Running" and so on.
QString StatusText(const QString& active, const QString& sub);

}  // namespace tw
