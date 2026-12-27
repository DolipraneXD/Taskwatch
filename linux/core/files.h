#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>

#include <optional>

namespace tw {

// Where the kernel's file trees are; tests point these at fixture folders.
struct Roots {
    QString proc = QStringLiteral("/proc");
    QString sys = QStringLiteral("/sys");
};

// The whole file, or an empty array when it can't be read.
QByteArray ReadBytes(const QString& path);
// The file as text without surrounding white space.
QString ReadText(const QString& path);
// The number in a one-value kernel file. Never depends on the user's locale.
std::optional<double> ReadNumber(const QString& path);
// Names in a folder, links included, sorted.
QStringList ListNames(const QString& path);
// Splits on runs of white space.
QList<QByteArray> Fields(const QByteArray& line);

}  // namespace tw
