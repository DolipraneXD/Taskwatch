#pragma once
#include <QPushButton>
#include <QWidget>

#include <functional>

class QCheckBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;

namespace tw {

// A widget that draws itself with one function.
class Canvas : public QWidget {
public:
    using Paint = std::function<void(QPainter&, const QRectF&)>;
    explicit Canvas(Paint paint, QWidget* parent = nullptr) : QWidget(parent), paint_(std::move(paint)) {}

protected:
    void paintEvent(QPaintEvent*) override;

private:
    Paint paint_;
};

// A button that calls `clicked`.
QPushButton* AddButton(QHBoxLayout* row, const QString& text, QWidget* owner, const std::function<void()>& clicked);
// A check box that reports every change.
QCheckBox* AddCheck(QHBoxLayout* row, const QString& text, bool checked, QWidget* owner, const std::function<void(bool)>& toggled);
// A filter box that Ctrl+F can reach.
QLineEdit* AddFilter(QHBoxLayout* row, const QString& hint, QWidget* owner, const std::function<void(QString)>& changed);
// A grey line of text for notes.
QLabel* MutedLabel(const QString& text);

// True when the user agrees.
bool Confirm(QWidget* owner, const QString& title, const QString& text);
// A message with one button.
void ShowError(QWidget* owner, const QString& text);
// Explains an errno from an action on another program.
QString ErrorText(int error);
// Puts the text on the clipboard.
void CopyText(const QString& text);
// Opens the folder that holds the file.
void OpenLocation(const QString& path);

}  // namespace tw
