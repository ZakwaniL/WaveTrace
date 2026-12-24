#include "form_model.h"
#include "canvas_model.h"

#include <QtWidgets>
#include <cmath>
#include <limits>

namespace {
constexpr int textPage = 65536;

// 网页模式下整个 Qt 面板都未显示。只排除页面自身显式隐藏的子控件和非当前页。
bool hidden(QWidget *w) {
    return w->isHidden() && w->testAttribute(Qt::WA_WState_ExplicitShowHide);
}

bool inPage(QWidget *w, QWidget *root) {
    for (; w && w != root; w = w->parentWidget()) {
        if (hidden(w) || w->isWindow())
            return false;
        auto *parent = w->parentWidget();
        if (!parent)
            return false;
        auto *stack = qobject_cast<QStackedLayout *>(parent->layout());
        if (stack && stack->stackingMode() == QStackedLayout::StackOne && stack->currentWidget() != w)
            return false;
    }
    return w && w == root;
}

bool validOption(QComboBox *box, int index) {
    if (index < 0 || index >= box->count())
        return false;
    auto cell = box->model()->index(index, box->modelColumn(), box->rootModelIndex());
    const auto flags = cell.flags();
    return flags.testFlag(Qt::ItemIsEnabled) && flags.testFlag(Qt::ItemIsSelectable);
}

QJsonObject combo(QComboBox *box) {
    QJsonArray items, disabled;
    for (int i = 0; i < box->count(); ++i) {
        items.append(box->itemText(i));
        if (!validOption(box, i))
            disabled.append(i);
    }
    const bool editable = box->isEditable() && box->lineEdit() && !box->lineEdit()->isReadOnly();
    QJsonObject out{
        {"kind", "select"},           {"items", items},       {"index", box->currentIndex()},
        {"text", box->currentText()}, {"editable", editable}, {"placeholder", box->placeholderText()}};
    if (!disabled.isEmpty())
        out["disabledItems"] = disabled;
    if (editable) {
        out["maxLength"] = box->lineEdit()->maxLength();
        if (!box->lineEdit()->placeholderText().isEmpty())
            out["placeholder"] = box->lineEdit()->placeholderText();
    }
    if (qobject_cast<QFontComboBox *>(box))
        out["font"] = true;
    if (box->property("webBaud").toBool())
        out["baud"] = true;
    if (box->property("webSerialPort").toBool())
        out["serialPort"] = true;
    const auto scan = box->property("webScan");
    if (scan.typeId() == QMetaType::QJsonObject)
        out["scan"] = scan.toJsonObject();
    return out;
}

bool changeCombo(QComboBox *box, const QString &op, const QJsonValue &value) {
    if (op == "set") {
        auto *line = box->lineEdit();
        if (!value.isString() || !box->isEditable() || !line || line->isReadOnly() ||
            value.toString().size() > line->maxLength())
            return false;
        box->setEditText(value.toString());
        return true;
    }
    const int index = value.toInt(-1);
    if (op != "select" || !validOption(box, index))
        return false;
    // setCurrentIndex 不产生 activated。命令历史和测试样例需要明确的用户选择事件。
    QPointer<QComboBox> guard(box);
    const auto label = box->itemText(index);
    box->setCurrentIndex(index);
    if (guard && box->currentIndex() == index)
        emit box->activated(index);
    if (guard)
        emit box->textActivated(label);
    return true;
}

bool changeLine(QLineEdit *line, const QString &op, const QJsonValue &value) {
    if (line->isReadOnly() || line->property("webFileField").toBool())
        return false;
    if (line->property("webTrackFocus").toBool() && line->echoMode() == QLineEdit::Normal) {
        if (op == "focus" && value.isBool()) {
            line->setProperty("webFocus", value.toBool());
            return true;
        }
        if (op == "cursor" && line->property("webFocus").toBool()) {
            const int index = value.toInt(-1);
            if (index < 0 || index > line->text().size())
                return false;
            line->setCursorPosition(index);
            return true;
        }
    }
    QPointer<QLineEdit> guard(line);
    if (op == "activate" && line->hasAcceptableInput()) {
        emit line->returnPressed();
        if (guard)
            emit line->editingFinished();
        return true;
    }
    if (op != "set" || !value.isString() || value.toString().size() > line->maxLength())
        return false;
    if (line->text() != value.toString()) {
        line->setText(value.toString());
        if (guard)
            emit line->textEdited(line->text());
    }
    return true;
}

template <typename Spin> QJsonObject number(Spin *box) {
    return {{"kind", "number"},        {"value", box->value()},        {"min", box->minimum()},
            {"max", box->maximum()},   {"step", box->singleStep()},    {"prefix", box->prefix()},
            {"suffix", box->suffix()}, {"readonly", box->isReadOnly()}};
}

bool numeric(const QJsonValue &value, double low, double high, bool integral = true) {
    const auto v = value.toDouble();
    return value.isDouble() && std::isfinite(v) && v >= low && v <= high && (!integral || std::trunc(v) == v);
}
} // namespace

void FormModel::reset() {
    // 不回收序号。旧页面中排队的消息不得命中新页面刚创建的控件。
    begin();
    end();
    ids.clear();
    entries.clear();
}

void FormModel::begin() {
    exposed.clear();
    building = true;
}

QJsonObject FormModel::describe(QWidget *root) {
    return building && root ? node(root, root) : QJsonObject{};
}

void FormModel::end() {
    // 保留仍存活但暂时切走的页面序号，回来时复用分页位置；销毁的字段不再占用映射。
    for (auto it = ids.begin(); it != ids.end();) {
        auto *widget = entries.value(it.value()).widget.data();
        if (!widget) {
            entries.remove(it.value());
            it = ids.erase(it);
        } else {
            if ((!exposed.contains(it.value()) || !widget->isEnabled()) &&
                widget->property("webFocus").toBool())
                widget->setProperty("webFocus", false);
            ++it;
        }
    }
    building = false;
}

int FormModel::identify(QWidget *w, QWidget *root) {
    int id = ids.value(w);
    if (!id || entries.value(id).widget.data() != w) {
        if (id)
            entries.remove(id);
        if (nextId == std::numeric_limits<int>::max())
            return 0;
        id = nextId++;
        ids.insert(w, id);
    }
    auto &entry = entries[id];
    entry.widget = w;
    entry.root = root;
    entry.table.clear();
    entry.cell = QPersistentModelIndex{};
    exposed.insert(id);
    return id;
}

QWidget *FormModel::lookup(int id) const {
    if (!exposed.contains(id))
        return nullptr;
    const auto entry = entries.value(id);
    auto *widget = entry.widget.data();
    if (!widget || !entry.root || !inPage(widget, entry.root))
        return nullptr;
    if (entry.table) {
        if (!entry.cell.isValid() || !entry.cell.flags().testFlag(Qt::ItemIsEnabled) ||
            entry.table->indexWidget(entry.cell) != widget)
            return nullptr;
        const auto owner = entries.value(ids.value(entry.table));
        if (entry.cell.row() < owner.start || entry.cell.row() >= owner.start + owner.count)
            return nullptr;
        if (auto *table = qobject_cast<QTableView *>(entry.table.data())) {
            if (table->isRowHidden(entry.cell.row()) || table->isColumnHidden(entry.cell.column()))
                return nullptr;
        } else if (auto *list = qobject_cast<QListView *>(entry.table.data())) {
            if (list->isRowHidden(entry.cell.row()))
                return nullptr;
        }
    }
    return widget;
}

QJsonObject FormModel::layout(QLayout *box, QWidget *root) {
    if (!box)
        return {};
    if (auto *stack = qobject_cast<QStackedLayout *>(box))
        return node(stack->currentWidget(), root);
    auto *form = qobject_cast<QFormLayout *>(box);
    auto *grid = qobject_cast<QGridLayout *>(box);
    auto *flow = qobject_cast<QBoxLayout *>(box);
    const bool horizontal = flow && (flow->direction() == QBoxLayout::LeftToRight ||
                                     flow->direction() == QBoxLayout::RightToLeft);
    QJsonArray children;
    for (int i = 0; i < box->count(); ++i) {
        auto *item = box->itemAt(i);
        if (!item)
            continue;
        QJsonObject child;
        if (auto *w = item->widget())
            child = node(w, root);
        else if (auto *nested = item->layout())
            child = layout(nested, root);
        else if (item->spacerItem())
            child["kind"] = "spacer";
        if (child.isEmpty())
            continue;
        if (form || grid) {
            int row = 0, col = 0, rows = 1, cols = 1;
            if (form) {
                QFormLayout::ItemRole role;
                form->getItemPosition(i, &row, &role);
                col = role == QFormLayout::FieldRole ? 1 : 0;
                cols = role == QFormLayout::SpanningRole ? 2 : 1;
            } else {
                grid->getItemPosition(i, &row, &col, &rows, &cols);
            }
            child["row"] = row;
            child["col"] = col;
            child["rowSpan"] = qMax(1, rows);
            child["colSpan"] = qMax(1, cols);
        }
        if (flow && flow->stretch(i))
            child["stretch"] = flow->stretch(i);
        children.append(child);
    }
    QJsonObject result{{"kind", form         ? "form"
                                : grid       ? "grid"
                                : horizontal ? "row"
                                             : "column"},
                       {"children", children}};
    if (grid || form)
        result["columns"] = grid ? grid->columnCount() : 2;
    return result;
}

QJsonObject FormModel::node(QWidget *w, QWidget *root) {
    if (!w || (w != root && hidden(w)))
        return {};
    const auto id = identify(w, root);
    if (!id)
        return {};
    QJsonObject out;
    const auto canvas = w->property("webCanvas").toString();
    if (!canvas.isEmpty()) {
        out = WebCanvas::describe(w);
        out["kind"] = "canvas";
        out["name"] = canvas;
    } else if (auto *tabs = qobject_cast<QTabWidget *>(w)) {
        QJsonArray items, disabled, children;
        for (int i = 0; i < tabs->count(); ++i) {
            items.append(tabs->tabText(i));
            if (!tabs->isTabVisible(i) || !tabs->isTabEnabled(i))
                disabled.append(i);
        }
        auto current = node(tabs->currentWidget(), root);
        if (!current.isEmpty())
            children.append(current);
        out = {{"kind", "tabs"},
               {"items", items},
               {"index", tabs->currentIndex()},
               {"disabledItems", disabled},
               {"children", children}};
    } else if (auto *stack = qobject_cast<QStackedWidget *>(w)) {
        return node(stack->currentWidget(), root);
    } else if (auto *scroll = qobject_cast<QScrollArea *>(w)) {
        return node(scroll->widget(), root);
    } else if (auto *split = qobject_cast<QSplitter *>(w)) {
        QJsonArray children;
        for (int i = 0; i < split->count(); ++i) {
            auto current = node(split->widget(i), root);
            if (!current.isEmpty())
                children.append(current);
        }
        out = {{"kind", "split"}, {"vertical", split->orientation() == Qt::Vertical}, {"children", children}};
    } else if (auto *label = qobject_cast<QLabel *>(w)) {
        if (label->text().isEmpty() && !label->pixmap().isNull())
            return {};
        out = {{"kind", "label"}, {"text", label->text()}};
    } else if (auto *button = qobject_cast<QAbstractButton *>(w)) {
        const bool check = qobject_cast<QCheckBox *>(w) || qobject_cast<QRadioButton *>(w);
        out = {{"kind", check ? "check" : "button"},
               {"text", button->text()},
               {"checkable", button->isCheckable()},
               {"checked", button->isChecked()}};
    } else if (auto *spin = qobject_cast<QSpinBox *>(w)) {
        out = number(spin);
    } else if (auto *spin = qobject_cast<QDoubleSpinBox *>(w)) {
        out = number(spin);
        out["decimals"] = spin->decimals();
    } else if (auto *slider = qobject_cast<QSlider *>(w)) {
        out = {{"kind", "slider"},
               {"min", slider->minimum()},
               {"max", slider->maximum()},
               {"value", slider->value()},
               {"step", slider->singleStep()}};
    } else if (auto *box = qobject_cast<QComboBox *>(w)) {
        out = combo(box);
    } else if (auto *line = qobject_cast<QLineEdit *>(w)) {
        const bool secret = line->echoMode() != QLineEdit::Normal;
        const bool file = line->property("webFileField").toBool();
        out = {{"kind", "input"},
               {"text", secret ? QString{} : line->text()},
               {"readonly", line->isReadOnly() || file},
               {"placeholder", line->placeholderText()},
               {"maxLength", line->maxLength()},
               {"password", secret},
               {"file", file}};
        if (!secret && line->property("webTrackFocus").toBool()) {
            out["trackFocus"] = true;
            if (line->hasSelectedText()) {
                out["selectionStart"] = line->selectionStart();
                out["selectionEnd"] = line->selectionEnd();
            }
        }
    } else if (auto *edit = qobject_cast<QPlainTextEdit *>(w)) {
        out = area(edit->document(), edit->placeholderText(), edit->isReadOnly(), entries[id]);
    } else if (auto *edit = qobject_cast<QTextEdit *>(w)) {
        out = area(edit->document(), edit->placeholderText(), edit->isReadOnly(), entries[id]);
    } else if (auto *view = qobject_cast<QAbstractItemView *>(w)) {
        out = collection(view, id, root);
    } else if (auto *group = qobject_cast<QGroupBox *>(w)) {
        out = {{"kind", "group"},
               {"text", group->title()},
               {"checkable", group->isCheckable()},
               {"checked", group->isChecked()},
               {"children", QJsonArray{layout(group->layout(), root)}}};
    } else if (w->layout()) {
        out = layout(w->layout(), root);
    } else {
        return {};
    }
    if (out.isEmpty())
        return {};
    out["id"] = id;
    if (!w->isEnabled())
        out["disabled"] = true;
    if (!w->objectName().isEmpty())
        out["style"] = w->objectName();
    if (!w->toolTip().isEmpty() && !out.value("password").toBool())
        out["tip"] = w->toolTip().left(2048);
    return out;
}

// 避免每次轮询都复制完整的固件转储或 DBC 文件。页边界不能截断 UTF-16 代理对。
QJsonObject FormModel::area(QTextDocument *doc, const QString &placeholder, bool readOnly, Entry &entry) {
    entry.total = qMax(0, doc->characterCount() - 1);
    entry.revision = doc->revision();
    if (entry.start >= entry.total || entry.total <= textPage)
        entry.start = 0;
    if (entry.start && doc->characterAt(entry.start).isLowSurrogate())
        --entry.start;
    int end = qMin(entry.start + textPage, entry.total);
    if (end < entry.total && doc->characterAt(end).isLowSurrogate())
        --end;
    entry.count = end - entry.start;
    QTextCursor cursor(doc);
    cursor.setPosition(entry.start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    auto text = cursor.selectedText().replace(QChar::ParagraphSeparator, '\n');
    return {
        {"kind", "area"},       {"text", text},         {"readonly", readOnly}, {"placeholder", placeholder},
        {"start", entry.start}, {"total", entry.total}, {"pageSize", textPage}, {"maxLength", textPage}};
}

bool FormModel::changeArea(QTextDocument *doc, const Entry &entry, const QJsonObject &action) {
    const auto value = action["value"];
    if (!value.isString() || value.toString().size() > textPage || doc->revision() != entry.revision ||
        (action.contains("start") && action["start"].toInt(-1) != entry.start))
        return false;
    QTextCursor cursor(doc);
    cursor.setPosition(entry.start);
    cursor.setPosition(entry.start + entry.count, QTextCursor::KeepAnchor);
    cursor.insertText(value.toString());
    return true;
}

bool FormModel::apply(const QJsonObject &action) {
    const int id = action["id"].toInt(-1);
    auto *w = lookup(id);
    if (building || !w || !w->isEnabled())
        return false;
    if (!w->property("webCanvas").toString().isEmpty())
        return WebCanvas::apply(w, action);
    const auto op = action["op"].toString();
    const auto value = action["value"];
    // 任何一次点击都可能打开对话框并重建表单，触发信号后不能再依赖哈希表中的引用。
    const auto entry = entries.value(id);
    if (op == "page") {
        const int start = value.toInt(-1);
        if (start < 0 || start >= entry.total || entry.total <= entry.count)
            return false;
        entries[id].start = start;
        return true;
    }
    if (auto *button = qobject_cast<QAbstractButton *>(w)) {
        if (op == "click")
            button->click();
        else if (op == "set" && value.isBool() && button->isCheckable()) {
            if (button->isChecked() != value.toBool())
                button->click();
        } else
            return false;
        return true;
    }
    if (auto *tabs = qobject_cast<QTabWidget *>(w)) {
        const int index = value.toInt(-1);
        if (op != "select" || index < 0 || index >= tabs->count() || !tabs->isTabVisible(index) ||
            !tabs->isTabEnabled(index))
            return false;
        QPointer<QTabWidget> guard(tabs);
        tabs->setCurrentIndex(index);
        if (guard)
            emit tabs->tabBarClicked(index);
        return true;
    }
    if (auto *box = qobject_cast<QComboBox *>(w))
        return changeCombo(box, op, value);
    if (auto *edit = qobject_cast<QLineEdit *>(w))
        return changeLine(edit, op, value);
    if (auto *view = qobject_cast<QAbstractItemView *>(w))
        return changeCell(view, entry, action);
    if (auto *slider = qobject_cast<QSlider *>(w)) {
        if ((op != "set" && op != "release") || !numeric(value, slider->minimum(), slider->maximum()))
            return false;
        QPointer<QSlider> guard(slider);
        slider->setSliderDown(true);
        if (guard)
            slider->setValue(value.toInt());
        if (guard && op == "release")
            slider->setSliderDown(false);
        return true;
    }
    if (op != "set")
        return false;
    if (auto *spin = qobject_cast<QSpinBox *>(w)) {
        if (spin->isReadOnly() || !numeric(value, spin->minimum(), spin->maximum()))
            return false;
        spin->setValue(value.toInt());
    } else if (auto *spin = qobject_cast<QDoubleSpinBox *>(w)) {
        if (spin->isReadOnly() || !numeric(value, spin->minimum(), spin->maximum(), false))
            return false;
        spin->setValue(value.toDouble());
    } else if (auto *edit = qobject_cast<QPlainTextEdit *>(w)) {
        return !edit->isReadOnly() && changeArea(edit->document(), entry, action);
    } else if (auto *edit = qobject_cast<QTextEdit *>(w)) {
        return !edit->isReadOnly() && changeArea(edit->document(), entry, action);
    } else if (auto *group = qobject_cast<QGroupBox *>(w)) {
        if (!group->isCheckable() || !value.isBool())
            return false;
        group->setChecked(value.toBool());
    } else {
        return false;
    }
    return true;
}
