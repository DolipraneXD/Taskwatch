#include "table.h"

#include "theme.h"

#include <QHeaderView>
#include <QPainter>

#include <algorithm>
#include <unordered_map>

namespace tw {

TableModel::TableModel(std::vector<Column> columns, QObject* parent) : QAbstractTableModel(parent), columns_(std::move(columns)) {}

// Keeps rows with the same key in place, so the view doesn't jump.
void TableModel::SetRows(std::vector<Row> rows) {
    std::unordered_map<QString, int> fresh;
    for (size_t i = 0; i < rows.size(); ++i) fresh.emplace(rows[i].key, static_cast<int>(i));
    for (int i = rowCount() - 1; i >= 0; --i) {
        if (fresh.contains(At(i).key)) continue;
        beginRemoveRows({}, i, i);
        rows_.erase(rows_.begin() + i);
        endRemoveRows();
    }
    for (Entry& e : rows_) {
        const auto it = fresh.find(e.row.key);
        e.order = it->second;
        e.row = std::move(rows[static_cast<size_t>(it->second)]);
        fresh.erase(it);
    }
    if (!rows_.empty()) emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
    if (fresh.empty()) return;
    std::vector<int> added;
    for (const auto& [key, at] : fresh) added.push_back(at);
    std::sort(added.begin(), added.end());
    beginInsertRows({}, rowCount(), rowCount() + static_cast<int>(added.size()) - 1);
    for (const int at : added) rows_.push_back({std::move(rows[static_cast<size_t>(at)]), at});
    endInsertRows();
}

int TableModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : static_cast<int>(rows_.size()); }
int TableModel::columnCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : static_cast<int>(columns_.size()); }

// Tooltips show long texts in full. They are escaped, because names of processes could hold markup.
QVariant TableModel::data(const QModelIndex& index, int role) const {
    const Cell& c = At(index.row()).cells.at(static_cast<size_t>(index.column()));
    const bool number = columns_[static_cast<size_t>(index.column())].number;
    switch (role) {
        case Qt::DisplayRole: return c.text;
        case Qt::ToolTipRole: return c.text.size() > 30 ? QVariant(c.text.toHtmlEscaped()) : QVariant();
        case Qt::DecorationRole: return c.icon.isNull() ? QVariant() : QVariant(c.icon);
        case Qt::ForegroundRole: return c.color.isValid() ? QVariant(c.color) : QVariant();
        case Qt::UserRole: return c.sort.isValid() ? c.sort : QVariant(c.text.toLower());
        case Qt::TextAlignmentRole: return int(Qt::AlignVCenter | (number ? Qt::AlignRight : Qt::AlignLeft));
        default: return {};
    }
}

// Titles stand on the same side as the values below them.
QVariant TableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal) return {};
    const Column& c = columns_.at(static_cast<size_t>(section));
    if (role == Qt::DisplayRole) return c.title;
    return role == Qt::TextAlignmentRole ? QVariant(int(Qt::AlignVCenter | (c.number ? Qt::AlignRight : Qt::AlignLeft))) : QVariant();
}

TableProxy::TableProxy(TableModel* model, QObject* parent) : QSortFilterProxyModel(parent), model_(model) {
    setSourceModel(model);
    setSortRole(Qt::UserRole);
}

// Upper and lower case are the same.
void TableProxy::SetFilter(const QString& text) {
    filter_ = text.trimmed();
    invalidate();
}

// The original order counts, and not the columns.
void TableProxy::SetFixedOrder(bool fixed) {
    fixed_ = fixed;
    invalidate();
}

// A match in any column is enough.
bool TableProxy::filterAcceptsRow(int row, const QModelIndex&) const {
    const auto& cells = model_->At(row).cells;
    return filter_.isEmpty() ||
           std::any_of(cells.begin(), cells.end(), [this](const Cell& c) { return c.text.contains(filter_, Qt::CaseInsensitive); });
}

// Sorts by the cells, or by the given order while that is fixed.
bool TableProxy::lessThan(const QModelIndex& a, const QModelIndex& b) const {
    if (!fixed_) return QSortFilterProxyModel::lessThan(a, b);
    // A descending sort turns the result around, so the given order is turned around with it.
    const bool before = model_->OrderOf(a.row()) < model_->OrderOf(b.row());
    return sortOrder() == Qt::AscendingOrder ? before : !before;
}

Table::Table(const std::vector<Column>& columns, QWidget* parent)
    : QTableView(parent), model_(new TableModel(columns, this)), proxy_(new TableProxy(model_, this)) {
    setModel(proxy_);
    setSelectionBehavior(SelectRows);
    setSelectionMode(SingleSelection);
    setShowGrid(false);
    setSortingEnabled(true);
    setWordWrap(false);
    setIconSize({16, 16});
    setContextMenuPolicy(Qt::CustomContextMenu);
    setHorizontalScrollMode(ScrollPerPixel);
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(28);
    horizontalHeader()->setHighlightSections(false);
    horizontalHeader()->setStretchLastSection(true);
    for (size_t i = 0; i < columns.size(); ++i) setColumnWidth(static_cast<int>(i), columns[i].width);
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, &Table::SelectionMoved);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint& at) {
        if (indexAt(at).isValid()) emit MenuRequested(viewport()->mapToGlobal(at));
    });
}

// Takes the arrow away too, as a click on a title does nothing then.
void Table::SetFixedOrder(bool fixed) {
    horizontalHeader()->setSortIndicatorShown(!fixed);
    proxy_->SetFixedOrder(fixed);
}

// The key survives sorting and filtering; a row number would not.
QString Table::SelectedKey() const {
    const QModelIndexList rows = selectionModel()->selectedRows();
    return rows.isEmpty() ? QString() : model_->At(proxy_->mapToSource(rows[0]).row()).key;
}

// Tabs let the text be pasted into a spreadsheet.
QString Table::SelectedText() const {
    const QModelIndexList rows = selectionModel()->selectedRows();
    QStringList out;
    if (!rows.isEmpty())
        for (const Cell& c : model_->At(proxy_->mapToSource(rows[0]).row()).cells) out << c.text.trimmed();
    return out.join(QLatin1Char('\t'));
}

// Does nothing when the row isn't there.
void Table::SelectKey(const QString& key) {
    for (int i = 0; i < proxy_->rowCount(); ++i)
        if (model_->At(proxy_->mapToSource(proxy_->index(i, 0)).row()).key == key) selectRow(i);
}

// Shown instead of an empty table, so it doesn't look broken.
void Table::SetEmptyText(const QString& text) {
    empty_ = text;
    viewport()->update();
}

// The table first, then the text for an empty one.
void Table::paintEvent(QPaintEvent* e) {
    QTableView::paintEvent(e);
    if (proxy_->rowCount() > 0 || empty_.isEmpty()) return;
    QPainter p(viewport());
    p.setPen(Pal().muted);
    p.drawText(viewport()->rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap, empty_);
}

}  // namespace tw
