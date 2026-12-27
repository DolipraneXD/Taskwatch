#pragma once
#include "files.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

// A throw-away /proc and /sys that a test fills with the files it needs.
class Fixture {
public:
    tw::Roots Roots() const { return {dir_.filePath("proc"), dir_.filePath("sys")}; }
    void Write(const QString& path, const QByteArray& text) const {
        const QString full = dir_.filePath(path);
        QDir().mkpath(QFileInfo(full).path());
        QFile f(full);
        if (f.open(QIODevice::WriteOnly)) f.write(text);
    }
    void Link(const QString& path, const QString& target) const {
        const QString full = dir_.filePath(path);
        QDir().mkpath(QFileInfo(full).path());
        QDir().mkpath(dir_.filePath(target));
        QFile::link(dir_.filePath(target), full);
    }
    QString Path(const QString& name) const { return dir_.filePath(name); }

private:
    QTemporaryDir dir_;
};
