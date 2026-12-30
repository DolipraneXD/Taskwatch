#pragma once
#include <QAbstractTableModel>
#include <QColor>
#include <QIcon>
#include <QSortFilterProxyModel>
#include <QTableView>

#include <vector>

namespace tw {

struct Column {
    QString title;
    int width = 100;
    bool number = false;
};
// `sort` orders the column; when it is empty the text does.
struct Cell {
    QString text;
    QVariant sort;
    QColor color;
    QIcon icon;
};
struct Row {
    QString key;
    std::vector<Cell> cells;
};

// Rows are matched by key on every update, so the selection and scroll position stay put.
class TableModel : public QAbstractTableModel {
public:
    TableModel(std::vector<Column> columns, QObject* parent);
    // Replaces the content and keeps what stays the same.
    void SetRows(std::vector<Row> rows);
    const Row& At(int row) const { return rows_.at(static_cast<size_t>(row)).row; }
    int OrderOf(int row) const { return rows_.at(static_cast<size_t>(row)).order; }
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    struct Entry {
        Row row;
        int order = 0;
    };
    std::vector<Column> columns_;
    std::vector<Entry> rows_;
};

class TableProxy : public QSortFilterProxyModel {
public:
    TableProxy(TableModel* model, QObject* parent);
    // Shows only rows that contain the text.
    void SetFilter(const QString& text);
    // Shows rows in the order they were given, for trees and grouped lists.
    void SetFixedOrder(bool fixed);

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;
    bool lessThan(const QModelIndex& a, const QModelIndex& b) const override;

private:
    TableModel* model_;
    QString filter_;
    bool fixed_ = false;
};

// The table used by every list page: sortable, filterable, with a context menu per row.
class Table : public QTableView {
    Q_OBJECT
public:
    explicit Table(const std::vector<Column>& columns, QWidget* parent = nullptr);
    void SetRows(std::vector<Row> rows) { model_->SetRows(std::move(rows)); }
    void SetFilter(const QString& text) { proxy_->SetFilter(text); }
    // Turns sorting off or on.
    void SetFixedOrder(bool fixed);
    void SortBy(int column, Qt::SortOrder order) { sortByColumn(column, order); }
    // The selected row's key, or an empty string.
    QString SelectedKey() const;
    // The selected row as text with tabs between the cells.
    QString SelectedText() const;
    // Selects the row with this key.
    void SelectKey(const QString& key);
    int VisibleRows() const { return proxy_->rowCount(); }
    // The text for a table without rows.
    void SetEmptyText(const QString& text);

signals:
    // Another row was selected, or none.
    void SelectionMoved();
    // A right click, or the menu key, on a row.
    void MenuRequested(QPoint globalPos);

protected:
    void paintEvent(QPaintEvent* e) override;

private:
    TableModel* model_;
    TableProxy* proxy_;
    QString empty_;
};

}  // namespace tw
