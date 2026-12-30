#include "form_model.h"

#include <QtWidgets>

namespace {
constexpr int rowsPerPage = 64;
constexpr int maxCellLength = 32767;

bool isList(QAbstractItemView *view) {
    return qobject_cast<QListView *>(view);
}

bool hiddenCell(QAbstractItemView *view, const QModelIndex &cell) {
    if (!cell.isValid())
        return true;
    if (auto *table = qobject_cast<QTableView *>(view))
        return table->isRowHidden(cell.row()) || table->isColumnHidden(cell.column());
    if (auto *list = qobject_cast<QListView *>(view))
        return list->isRowHidden(cell.row());
    return true;
}

bool editable(QAbstractItemView *view, const QModelIndex &cell) {
    const auto flags = cell.flags();
    return view->editTriggers() != QAbstractItemView::NoEditTriggers && flags.testFlag(Qt::ItemIsEditable) &&
           flags.testFlag(Qt::ItemIsEnabled) && !view->indexWidget(cell);
}

bool checkable(const QModelIndex &cell) {
    return cell.flags().testFlag(Qt::ItemIsUserCheckable) && cell.data(Qt::CheckStateRole).isValid();
}
} // namespace

QJsonObject FormModel::collection(QAbstractItemView *view, int id, QWidget *root) {
    auto *model = view->model();
    if (!model || (!isList(view) && !qobject_cast<QTableView *>(view)))
        return {};
    const auto parent = view->rootIndex();
    const int total = model->rowCount(parent);
    const int selected = view->currentIndex().row();
    auto state = entries.value(id);
    // 自动化步骤增加行时跟到新行，用户手动翻页时不强行跳回选中行。
    if (selected >= 0 && selected != state.lastRow &&
        (selected < state.start || selected >= state.start + rowsPerPage))
        state.start = selected / rowsPerPage * rowsPerPage;
    if (state.start >= total)
        state.start = qMax(0, total - 1) / rowsPerPage * rowsPerPage;
    state.lastRow = selected;
    state.total = total;
    state.count = qMin(rowsPerPage, total - state.start);
    entries[id] = state;
    // 记录内嵌控件对应的真实索引，处理操作时还会核对它是否仍在当前页。
    const auto embedded = [&](const QModelIndex &cell) {
        const auto child = node(view->indexWidget(cell), root);
        const int childId = child.value("id").toInt();
        if (childId) {
            entries[childId].table = view;
            entries[childId].cell = cell;
        }
        return child;
    };
    QJsonObject out{{"index", selected}, {"start", state.start}, {"total", total}, {"pageSize", rowsPerPage}};
    if (isList(view)) {
        QJsonArray items, disabled, readonly, checks;
        QJsonObject widgets;
        bool anyCheck = false;
        for (int row = state.start; row < state.start + state.count; ++row) {
            const auto cell = model->index(row, 0, parent);
            const auto flags = cell.flags();
            const bool hidden = hiddenCell(view, cell);
            items.append(hidden ? QString{} : cell.data().toString());
            if (hidden || !flags.testFlag(Qt::ItemIsEnabled) || !flags.testFlag(Qt::ItemIsSelectable))
                disabled.append(row);
            if (hidden || !editable(view, cell))
                readonly.append(row);
            if (!hidden) {
                const auto child = embedded(cell);
                if (!child.isEmpty())
                    widgets[QString::number(row)] = child;
            }
            if (!hidden && checkable(cell)) {
                checks.append(cell.data(Qt::CheckStateRole).toInt() == Qt::Checked);
                anyCheck = true;
            } else {
                checks.append(QJsonValue::Null);
            }
        }
        out["kind"] = "list";
        out["items"] = items;
        out["disabledItems"] = disabled;
        out["readonlyItems"] = readonly;
        if (anyCheck)
            out["checks"] = checks;
        if (!widgets.isEmpty())
            out["widgets"] = widgets;
        return out;
    }
    const int columns = model->columnCount(parent);
    QJsonArray headers, rows;
    for (int col = 0; col < columns; ++col)
        headers.append(model->headerData(col, Qt::Horizontal).toString());
    for (int row = state.start; row < state.start + state.count; ++row) {
        QJsonArray cells;
        for (int col = 0; col < columns; ++col) {
            const auto cell = model->index(row, col, parent);
            if (hiddenCell(view, cell)) {
                cells.append(QJsonObject{{"text", ""}, {"readonly", true}, {"disabled", true}});
                continue;
            }
            const auto flags = cell.flags();
            const auto text = cell.data().toString();
            const auto tip = cell.data(Qt::ToolTipRole).toString();
            QJsonObject data{{"text", text}, {"readonly", !editable(view, cell)}};
            if (!tip.isEmpty() && tip != text)
                data["tip"] = tip.left(2048);
            if (!flags.testFlag(Qt::ItemIsEnabled))
                data["disabled"] = true;
            if (checkable(cell))
                data["checked"] = cell.data(Qt::CheckStateRole).toInt() == Qt::Checked;
            const auto child = embedded(cell);
            if (!child.isEmpty())
                data["widget"] = child;
            cells.append(data);
        }
        rows.append(cells);
    }
    out["kind"] = "table";
    const auto scope = view->property("webCommitScope").toString();
    if (!scope.isEmpty()) out["commitScope"] = scope;
    out["headers"] = headers;
    out["rows"] = rows;
    out["col"] = view->currentIndex().column();
    return out;
}

bool FormModel::changeCell(QAbstractItemView *view, const Entry &entry, const QJsonObject &action) {
    auto *model = view->model();
    const auto op = action["op"].toString();
    const int row = action["row"].toInt(-1);
    const int col = action.contains("col") ? action["col"].toInt(-1) : 0;
    if (!model || row < entry.start || row >= entry.start + entry.count || col < 0 ||
        (isList(view) && col != 0) || col >= model->columnCount(view->rootIndex()) ||
        row >= model->rowCount(view->rootIndex()))
        return false;
    const auto cell = model->index(row, col, view->rootIndex());
    if (hiddenCell(view, cell) || !cell.flags().testFlag(Qt::ItemIsEnabled))
        return false;
    if (op == "cell") {
        // 切换模拟区或起始地址后，延迟到达的编辑不能写入新地址。
        const auto scope = view->property("webCommitScope").toString();
        if (!scope.isEmpty() && action["commitScope"] != scope) return false;
        const auto value = action["value"];
        if (view->indexWidget(cell))
            return false;
        if (value.isBool() && checkable(cell))
            return model->setData(cell, value.toBool() ? Qt::Checked : Qt::Unchecked, Qt::CheckStateRole);
        if (!editable(view, cell) || !value.isString() || value.toString().size() > maxCellLength)
            return false;
        return model->setData(cell, value.toString(), Qt::EditRole);
    }
    if ((op != "select" && op != "activate") || !cell.flags().testFlag(Qt::ItemIsSelectable) ||
        view->selectionMode() == QAbstractItemView::NoSelection)
        return false;
    // Qt 自行将双击信号转给 QListWidget::itemDoubleClicked 等，避免重复打开工程或执行跳转。
    QPointer<QAbstractItemView> guard(view);
    const QPersistentModelIndex selected(cell);
    view->setCurrentIndex(cell);
    if (guard && selected.isValid() && view->model() == selected.model()) {
        if (op == "activate")
            emit view->doubleClicked(selected);
        else
            emit view->clicked(selected);
    }
    return true;
}
