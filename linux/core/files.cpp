#include "files.h"

#include <QDir>
#include <QFile>

namespace tw {

// Reads to the end instead of trusting the size, because files in /proc claim to be empty.
QByteArray ReadBytes(const QString& path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString ReadText(const QString& path) { return QString::fromUtf8(ReadBytes(path)).trimmed(); }

// Always expects a decimal point, whatever the user's language is.
std::optional<double> ReadNumber(const QString& path) {
    bool ok = false;
    const double v = ReadBytes(path).trimmed().toDouble(&ok);
    return ok ? std::optional<double>(v) : std::nullopt;
}

// Hidden names are left out. A folder that doesn't exist gives an empty list.
QStringList ListNames(const QString& path) {
    return QDir(path).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System | QDir::Hidden, QDir::Name);
}

// Splits at any run of spaces, as the tables in /proc are padded.
QList<QByteArray> Fields(const QByteArray& line) {
    const QByteArray simple = line.simplified();
    return simple.isEmpty() ? QList<QByteArray>() : simple.split(' ');
}

}  // namespace tw
