#pragma once
#include <QObject>

class QSystemTrayIcon;

namespace tw {

// Shows a desktop notification. Does nothing when the desktop has no notification service.
void Notify(const QString& title, const QString& text);

// Makes this the only running Taskwatch. When there is one already, asks it to come forward and returns false.
// `window` needs a scriptable slot named Raise.
bool BecomeOnlyInstance(QObject* window);
// True when another Taskwatch answered and was asked to come forward.
bool RaiseOtherInstance();

// Starts a command line as the user typed it. Returns false when the program can't be started.
bool RunCommand(const QString& line);

}  // namespace tw
