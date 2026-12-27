#include "desktop.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDir>
#include <QProcess>
#include <QVariantMap>

namespace tw {
namespace {

const QString kName = QStringLiteral("io.github.DolipraneXD.Taskwatch"), kPath = QStringLiteral("/Window");

}  // namespace

// Doesn't wait for an answer: a slow notification service must not hold up the window.
void Notify(const QString& title, const QString& text) {
    const QString service = QStringLiteral("org.freedesktop.Notifications");
    QDBusMessage m = QDBusMessage::createMethodCall(service, QStringLiteral("/org/freedesktop/Notifications"), service, QStringLiteral("Notify"));
    // The text may hold program names, and the notification service would read "<" as markup.
    m.setArguments({QStringLiteral("Taskwatch"), 0U, QStringLiteral("taskwatch"), title, text.toHtmlEscaped(), QStringList(), QVariantMap(), -1});
    QDBusConnection::sessionBus().send(m);
}

// The three seconds allow for a copy that is just starting.
bool RaiseOtherInstance() {
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface()->isServiceRegistered(kName)) return false;
    const QDBusMessage reply = bus.call(QDBusMessage::createMethodCall(kName, kPath, kName, QStringLiteral("Raise")), QDBus::Block, 3000);
    return reply.type() == QDBusMessage::ReplyMessage;
}

// The name on the session bus belongs to one program at a time, which makes it a good lock.
bool BecomeOnlyInstance(QObject* window) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    // Without a session bus there is no way to tell, so the program just runs.
    if (!bus.isConnected()) return true;
    bus.registerObject(kPath, kName, window, QDBusConnection::ExportScriptableSlots);
    return bus.registerService(kName) || !RaiseOtherInstance();
}

// No shell is involved, so characters like ";" and "$" have no special meaning.
bool RunCommand(const QString& line) {
    QStringList parts = QProcess::splitCommand(line);
    if (parts.isEmpty()) return false;
    const QString program = parts.takeFirst();
    return QProcess::startDetached(program, parts, QDir::homePath());
}

}  // namespace tw
