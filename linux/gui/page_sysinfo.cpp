#include "async.h"
#include "page.h"
#include "sysinfo.h"
#include "widgets.h"

#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QLabel>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

namespace tw {
namespace {

// The real number of pixels, before the desktop's scaling.
InfoCard DisplayCard() {
    InfoCard card{QStringLiteral("Displays"), {}};
    for (const QScreen* s : QGuiApplication::screens()) {
        const QSize pixels = (QSizeF(s->size()) * s->devicePixelRatio()).toSize();
        const QString name = QStringLiteral("%1 %2").arg(s->manufacturer(), s->model()).simplified();
        card.facts.emplace_back(name.isEmpty() ? s->name() : name, QStringLiteral("%1 × %2 at %3 Hz").arg(pixels.width()).arg(pixels.height()).arg(qRound(s->refreshRate())));
    }
    return card;
}

// The text can be selected, because these facts are often copied into a search.
QLabel* ValueLabel(const QString& text) {
    auto* label = new QLabel(text.trimmed().isEmpty() ? QStringLiteral("Not reported") : text);
    // Device names come from hardware, so they are never read as markup.
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

// A frame with a title and one line per fact.
QWidget* CardWidget(const InfoCard& card) {
    auto* frame = new QFrame;
    frame->setObjectName(QStringLiteral("card"));
    auto* column = new QVBoxLayout(frame);
    column->setContentsMargins(16, 12, 16, 14);
    auto* title = new QLabel(card.title);
    title->setFont(FontFor(Face::PanelTitle));
    column->addWidget(title);
    auto* form = new QFormLayout;
    form->setVerticalSpacing(8);
    form->setHorizontalSpacing(18);
    for (const auto& [name, value] : card.facts) {
        QLabel* label = MutedLabel(name);
        label->setTextFormat(Qt::PlainText);
        label->setFixedWidth(170);
        form->addRow(label, ValueLabel(value));
    }
    column->addLayout(form);
    return frame;
}

// What this PC is made of. Each card goes into the shorter of two columns.
class SystemInfoPage : public Page {
public:
    explicit SystemInfoPage(Context& c) : Page(c) {
        auto* column = new QVBoxLayout(this);
        column->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QHBoxLayout;
        AddButton(bar, QStringLiteral("Refresh"), this, [this] { Fill(); });
        AddButton(bar, QStringLiteral("Copy all"), this, [this] { CopyText(AllText()); });
        bar->addStretch();
        column->addLayout(bar);
        scroll_ = new QScrollArea;
        scroll_->setWidgetResizable(true);
        column->addWidget(scroll_, 1);
    }
    QString Title() const override { return QStringLiteral("System Info"); }
    bool Framed() const override { return false; }
    // These facts don't change while the page is open.
    void OnTick() override {}
    // Reads once; the Refresh button does it again.
    void OnShown() override {
        if (cards_.empty()) Fill();
    }

private:
    // Builds all cards again and drops the old ones.
    void Fill() {
        cards_ = ReadSystemInfo(sampler_);
        cards_.insert(cards_.begin() + 5, DisplayCard());
        auto* holder = new QWidget;
        holder->setObjectName(QStringLiteral("cards"));
        auto* row = new QHBoxLayout(holder);
        row->setContentsMargins(0, 0, 6, 0);
        row->setSpacing(16);
        QVBoxLayout* columns[2];
        size_t rows[2] = {0, 0};
        for (QVBoxLayout*& c : columns) {
            c = new QVBoxLayout;
            c->setSpacing(16);
            row->addLayout(c, 1);
        }
        for (const InfoCard& card : cards_) {
            const int shorter = rows[1] < rows[0] ? 1 : 0;
            columns[shorter]->addWidget(CardWidget(card));
            // The title and margins are worth about two rows.
            rows[shorter] += card.facts.size() + 2;
        }
        for (QVBoxLayout* c : columns) c->addStretch();
        scroll_->setWidget(holder);
    }
    // Everything as plain text, for a question in a forum.
    QString AllText() const {
        QString out;
        for (const InfoCard& card : cards_) {
            out += card.title + QLatin1Char('\n');
            for (const auto& [name, value] : card.facts) out += QStringLiteral("  %1: %2\n").arg(name, value);
        }
        return out;
    }

    std::vector<InfoCard> cards_;
    QScrollArea* scroll_;
};

}  // namespace

Page* MakeSystemInfoPage(Context& context) { return new SystemInfoPage(context); }

}  // namespace tw
