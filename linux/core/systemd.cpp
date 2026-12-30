#include "systemd.h"

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVariant>

#include <map>
#include <set>

namespace tw {
namespace {

const QString kSystemd = QStringLiteral("org.freedesktop.systemd1");
const QString kSystemdPath = QStringLiteral("/org/freedesktop/systemd1");
const QString kManager = QStringLiteral("org.freedesktop.systemd1.Manager");
const QString kLogin = QStringLiteral("org.freedesktop.login1");
const QString kLoginPath = QStringLiteral("/org/freedesktop/login1");
const QString kLoginManager = QStringLiteral("org.freedesktop.login1.Manager");
const QString kService = QStringLiteral(".service");
// Long enough for the user to type a password.
constexpr int kAskTimeoutMs = 120000, kReadTimeoutMs = 10000;

struct Call {
    QString service, path, interface, method;
    QVariantList arguments = {};
};

// A question that changes nothing. It gives up after ten seconds.
QDBusMessage Read(const QDBusConnection& bus, const Call& c) {
    QDBusMessage m = QDBusMessage::createMethodCall(c.service, c.path, c.interface, c.method);
    m.setArguments(c.arguments);
    return bus.call(m, QDBus::Block, kReadTimeoutMs);
}

// A request that may need the user's password, which the desktop asks for.
QString Change(const QDBusConnection& bus, const Call& c) {
    QDBusMessage m = QDBusMessage::createMethodCall(c.service, c.path, c.interface, c.method);
    m.setArguments(c.arguments);
    m.setInteractiveAuthorizationAllowed(true);
    const QDBusMessage reply = bus.call(m, QDBus::Block, kAskTimeoutMs);
    return reply.type() == QDBusMessage::ErrorMessage ? reply.errorMessage() : QString();
}

// One property of an object, or an invalid value when it can't be read.
QVariant Property(const QDBusConnection& bus, const QString& service, const QString& path, const QString& interface, const QString& name) {
    const QDBusMessage reply = Read(bus, {service, path, QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("Get"), {interface, name}});
    const QVariantList values = reply.arguments();
    return values.isEmpty() ? QVariant() : values[0].value<QDBusVariant>().variant();
}

// Unit file name -> state, such as "sshd.service" -> "enabled".
std::map<QString, QString> UnitFiles(const QDBusConnection& bus) {
    std::map<QString, QString> out;
    const QDBusMessage reply = Read(bus, {kSystemd, kSystemdPath, kManager, QStringLiteral("ListUnitFiles")});
    if (reply.arguments().isEmpty()) return out;
    const auto list = reply.arguments().at(0).value<QDBusArgument>();
    list.beginArray();
    while (!list.atEnd()) {
        QString path, state;
        list.beginStructure();
        list >> path >> state;
        list.endStructure();
        out[path.section(QLatin1Char('/'), -1)] = state;
    }
    list.endArray();
    return out;
}

// getty@tty1.service comes from the file getty@.service.
QString FileOf(const QString& unit) {
    const qsizetype at = unit.indexOf(QLatin1Char('@'));
    return at < 0 ? unit : unit.left(at + 1) + unit.mid(unit.lastIndexOf(QLatin1Char('.')));
}

struct UnitLine {
    QString name, description, load, active, sub, following, job;
    QDBusObjectPath path, jobPath;
    uint jobId = 0;
};

// Reads one entry of ListUnits. The order of the fields is fixed by systemd.
UnitLine NextUnit(const QDBusArgument& list) {
    UnitLine u;
    list.beginStructure();
    list >> u.name >> u.description >> u.load >> u.active >> u.sub >> u.following >> u.path >> u.jobId >> u.job >> u.jobPath;
    list.endStructure();
    return u;
}

// Looks for the unit itself first and then for the template it was made from.
QString StateOf(const std::map<QString, QString>& files, const QString& unit) {
    const auto exact = files.find(unit);
    if (exact != files.end()) return exact->second;
    const auto shared = files.find(FileOf(unit));
    return shared == files.end() ? QString() : shared->second;
}

}  // namespace

// States this version doesn't know are shown as systemd writes them.
QString StartupText(const QString& state) {
    static const std::map<QString, QString> names{
        {QStringLiteral("enabled"), QStringLiteral("Automatic")},         {QStringLiteral("enabled-runtime"), QStringLiteral("Automatic (this boot)")},
        {QStringLiteral("disabled"), QStringLiteral("Manual")},           {QStringLiteral("static"), QStringLiteral("When needed")},
        {QStringLiteral("indirect"), QStringLiteral("When needed")},      {QStringLiteral("alias"), QStringLiteral("When needed")},
        {QStringLiteral("generated"), QStringLiteral("Generated")},       {QStringLiteral("transient"), QStringLiteral("Temporary")},
        {QStringLiteral("masked"), QStringLiteral("Disabled")},           {QStringLiteral("masked-runtime"), QStringLiteral("Disabled")}};
    const auto it = names.find(state);
    return it == names.end() ? state : it->second;
}

// "exited" is good news: the service did its work and ended.
QString StatusText(const QString& active, const QString& sub) {
    if (active == QLatin1String("active")) return sub == QLatin1String("exited") ? QStringLiteral("Finished") : QStringLiteral("Running");
    if (active == QLatin1String("failed")) return QStringLiteral("Failed");
    if (active == QLatin1String("activating")) return QStringLiteral("Starting");
    return active == QLatin1String("deactivating") ? QStringLiteral("Stopping") : QStringLiteral("Stopped");
}

namespace {

// Services that are installed but not loaded, because nothing has needed them since the start.
void AddUnloaded(const std::map<QString, QString>& files, std::vector<Service>& services) {
    std::set<QString> known;
    for (const Service& s : services) known.insert(s.unit);
    for (const auto& [name, state] : files) {
        // "name@.service" is a template and an alias is a second name; neither can be started as it is.
        const bool usable = name.endsWith(kService) && !name.endsWith(QLatin1String("@.service")) && state != QLatin1String("alias");
        const QString unit = name.chopped(std::min(kService.size(), name.size()));
        if (usable && !known.contains(unit)) services.push_back({unit, {}, StatusText({}, {}), StartupText(state)});
    }
}

}  // namespace

// Loaded units come with their state, and the rest is filled in from the installed files.
Listing<Service> ReadServices() {
    const QDBusConnection bus = QDBusConnection::systemBus();
    const QDBusMessage reply = Read(bus, {kSystemd, kSystemdPath, kManager, QStringLiteral("ListUnits")});
    if (reply.arguments().isEmpty() || reply.type() == QDBusMessage::ErrorMessage)
        return {{}, QStringLiteral("Services need systemd, and it didn't answer. ") + reply.errorMessage()};
    const auto files = UnitFiles(bus);
    Listing<Service> out;
    const auto list = reply.arguments().at(0).value<QDBusArgument>();
    list.beginArray();
    while (!list.atEnd()) {
        const UnitLine u = NextUnit(list);
        if (!u.name.endsWith(kService) || u.load == QLatin1String("not-found")) continue;
        Service s{u.name.chopped(kService.size()), u.description, StatusText(u.active, u.sub), StartupText(StateOf(files, u.name))};
        s.running = u.active == QLatin1String("active");
        s.failed = u.active == QLatin1String("failed");
        if (s.running)
            s.pid = Property(bus, kSystemd, u.path.path(), QStringLiteral("org.freedesktop.systemd1.Service"), QStringLiteral("MainPID")).toInt();
        out.items.push_back(std::move(s));
    }
    list.endArray();
    AddUnloaded(files, out.items);
    return out;
}

// Only services that can be turned on or off; the others start when something needs them.
Listing<Service> ReadUserStartupServices() {
    Listing<Service> out;
    for (const auto& [unit, state] : UnitFiles(QDBusConnection::sessionBus()))
        if (unit.endsWith(kService) && (state == QLatin1String("enabled") || state == QLatin1String("disabled")))
            out.items.push_back({unit, {}, {}, state});
    return out;
}

// Everybody who is signed in, at this PC or from another one.
Listing<Session> ReadSessions() {
    const QDBusConnection bus = QDBusConnection::systemBus();
    const QDBusMessage reply = Read(bus, {kLogin, kLoginPath, kLoginManager, QStringLiteral("ListSessions")});
    if (reply.arguments().isEmpty() || reply.type() == QDBusMessage::ErrorMessage)
        return {{}, QStringLiteral("The login service didn't answer. ") + reply.errorMessage()};
    Listing<Session> out;
    const auto list = reply.arguments().at(0).value<QDBusArgument>();
    list.beginArray();
    while (!list.atEnd()) {
        Session s;
        QDBusObjectPath path;
        list.beginStructure();
        list >> s.id >> s.uid >> s.user >> s.seat >> path;
        list.endStructure();
        const auto get = [&](const char* name) {
            return Property(bus, kLogin, path.path(), QStringLiteral("org.freedesktop.login1.Session"), QLatin1String(name));
        };
        s.active = get("Active").toBool();
        s.remote = get("Remote").toBool();
        s.type = get("Type").toString();
        if (get("IdleHint").toBool()) s.idleSinceMs = static_cast<qint64>(get("IdleSinceHint").toULongLong() / 1000);
        s.state = get("Class").toString();
        // systemd's own per-user manager is listed as a session too, but nobody signed in to it.
        if (!s.state.startsWith(QLatin1String("manager"))) out.items.push_back(std::move(s));
    }
    list.endArray();
    return out;
}

// "replace" is what systemctl uses too: the new request wins over one that is still waiting.
QString ChangeService(const QString& verb, const QString& unit) {
    return Change(QDBusConnection::systemBus(), {kSystemd, kSystemdPath, kManager, verb, {unit + kService, QStringLiteral("replace")}});
}

// systemd stops these without asking, so the user should hear about them first.
QStringList RunningDependents(const QString& unit) {
    const QDBusConnection bus = QDBusConnection::systemBus();
    const auto path = [&](const QString& name) {
        const QVariantList reply = Read(bus, {kSystemd, kSystemdPath, kManager, QStringLiteral("GetUnit"), {name}}).arguments();
        return reply.isEmpty() ? QString() : reply[0].value<QDBusObjectPath>().path();
    };
    const QString unitInterface = QStringLiteral("org.freedesktop.systemd1.Unit"), self = path(unit + kService);
    QStringList out;
    for (const char* link : {"RequiredBy", "BoundBy", "ConsistsOf"})
        for (const QString& name : Property(bus, kSystemd, self, unitInterface, QLatin1String(link)).toStringList())
            if (name.endsWith(kService) && Property(bus, kSystemd, path(name), unitInterface, QStringLiteral("ActiveState")) == QStringLiteral("active"))
                out << name.chopped(kService.size());
    out.removeDuplicates();
    return out;
}

// The message bus, the login service and every common login screen.
bool EndsSession(const QString& unit) {
    static const QStringList names{QStringLiteral("dbus"), QStringLiteral("dbus-broker"), QStringLiteral("systemd-logind"), QStringLiteral("display-manager"),
                                   QStringLiteral("greetd"), QStringLiteral("sddm"), QStringLiteral("gdm"), QStringLiteral("gdm3"),
                                   QStringLiteral("lightdm"), QStringLiteral("ly"), QStringLiteral("plasmalogin")};
    return names.contains(unit) || unit.startsWith(QLatin1String("user@"));
}

// The same as signing out, but without a chance to save.
QString EndSession(const QString& id) {
    return Change(QDBusConnection::systemBus(), {kLogin, kLoginPath, kLoginManager, QStringLiteral("TerminateSession"), {id}});
}

// Changes the user's own configuration only, so no password is needed.
QString SetUserServiceEnabled(const QString& unit, bool enabled) {
    QVariantList arguments{QStringList{unit}, false};
    if (enabled) arguments << false;
    const QString method = enabled ? QStringLiteral("EnableUnitFiles") : QStringLiteral("DisableUnitFiles");
    return Change(QDBusConnection::sessionBus(), {kSystemd, kSystemdPath, kManager, method, arguments});
}

}  // namespace tw
