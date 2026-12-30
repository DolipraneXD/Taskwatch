#pragma once
#include "async.h"
#include "page.h"
#include "table.h"
#include "widgets.h"

#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

namespace tw {

// A page with a row of controls, a table that fills it, and a line of text below.
class ListPage : public Page {
    Q_OBJECT
public:
    ListPage(Context& context, const std::vector<Column>& columns) : Page(context), table_(new Table(columns, this)), note_(MutedLabel({})) {
        column_ = new QVBoxLayout(this);
        column_->setContentsMargins(0, 0, 0, 0);
        bar_ = new QHBoxLayout;
        column_->addLayout(bar_);
        column_->addWidget(table_, 1);
        column_->addWidget(note_);
    }
    // Pages without a filter box ignore Ctrl+F.
    void FocusFilter() override {
        if (filter_) filter_->setFocus();
    }

protected:
    // Filters the rows as the user types.
    void AddFilterBox(const QString& hint) {
        filter_ = AddFilter(bar_, hint, this, [this](const QString& text) { table_->SetFilter(text); });
    }
    // Reads on another thread, one read at a time, and hands the result to `show` back here.
    template <class Work, class Show>
    void Load(Work work, Show show) {
        if (busy_) return;
        busy_ = true;
        age_.start();
        RunAsync(this, std::move(work), [this, show](const std::invoke_result_t<Work>& result) {
            busy_ = false;
            show(result);
        });
    }
    // True when the last read started longer ago than this.
    bool Older(qint64 ms) const { return !age_.isValid() || age_.elapsed() > ms; }
    // Makes the next Older() true, after a change.
    void Expire() { age_.invalidate(); }

    QVBoxLayout* column_;
    QHBoxLayout* bar_;
    Table* table_;
    QLabel* note_;
    QLineEdit* filter_ = nullptr;

private:
    bool busy_ = false;
    QElapsedTimer age_;
};

}  // namespace tw
