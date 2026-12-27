#include "widgets.h"

#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QUrl>

#include <cerrno>
#include <cstring>

namespace tw {
namespace {

// Process names can hold anything, so message boxes never read their text as markup.
int ShowBox(QWidget* owner, QMessageBox::Icon icon, const QString& title, const QString& text, QMessageBox::StandardButtons buttons) {
    QMessageBox box(icon, title, text, buttons, owner);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(buttons.testFlag(QMessageBox::Cancel) ? QMessageBox::Cancel : QMessageBox::Ok);
    return box.exec();
}

}  // namespace

void Canvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    paint_(p, rect());
}

// Adds a button at the end of the row.
QPushButton* AddButton(QHBoxLayout* row, const QString& text, QWidget* owner, const std::function<void()>& clicked) {
    auto* b = new QPushButton(text, owner);
    QObject::connect(b, &QPushButton::clicked, owner, clicked);
    row->addWidget(b);
    return b;
}

// Adds a check box at the end of the row.
QCheckBox* AddCheck(QHBoxLayout* row, const QString& text, bool checked, QWidget* owner, const std::function<void(bool)>& toggled) {
    auto* c = new QCheckBox(text, owner);
    c->setChecked(checked);
    QObject::connect(c, &QCheckBox::toggled, owner, toggled);
    row->addWidget(c);
    return c;
}

// The small cross in the box clears it.
QLineEdit* AddFilter(QHBoxLayout* row, const QString& hint, QWidget* owner, const std::function<void(QString)>& changed) {
    auto* e = new QLineEdit(owner);
    e->setPlaceholderText(hint);
    e->setAccessibleName(hint);
    e->setClearButtonEnabled(true);
    e->setMinimumWidth(280);
    QObject::connect(e, &QLineEdit::textChanged, owner, changed);
    row->addWidget(e);
    return e;
}

// Follows the theme, as it uses a role and not a fixed colour.
QLabel* MutedLabel(const QString& text) {
    auto* l = new QLabel(text);
    // Placeholder text is the palette's muted colour and follows the theme.
    l->setForegroundRole(QPalette::PlaceholderText);
    l->setWordWrap(true);
    return l;
}

// Cancel is the default, so a stray Enter does no harm.
bool Confirm(QWidget* owner, const QString& title, const QString& text) {
    return ShowBox(owner, QMessageBox::Question, title, text, QMessageBox::Yes | QMessageBox::Cancel) == QMessageBox::Yes;
}

// Says what went wrong and waits for the user.
void ShowError(QWidget* owner, const QString& text) {
    ShowBox(owner, QMessageBox::Warning, QStringLiteral("Taskwatch"), text, QMessageBox::Ok);
}

// The usual causes in plain words, and the system's own text for the rest.
QString ErrorText(int error) {
    if (error == ESRCH) return QStringLiteral("It has already ended.");
    if (error == EPERM || error == EACCES)
        return QStringLiteral("Linux didn't allow it. The process belongs to another user, or the change needs administrator rights.");
    return QString::fromLocal8Bit(strerror(error));
}

void CopyText(const QString& text) { QGuiApplication::clipboard()->setText(text); }

void OpenLocation(const QString& path) { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).path())); }

}  // namespace tw
