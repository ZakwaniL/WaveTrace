#include "web_dialog.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QEventLoop>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace WebDialog {
namespace {
// QDialog 自身有窗口标志，不能用 window() 寻找嵌套表单所属的工作台。
QWidget *root(QWidget *w) {
    while (w && w->parentWidget())
        w = w->parentWidget();
    return w;
}

// 仅由 GUI 线程读写。允许多个工作台同时等待各自的确认。
QList<Registration *> stack;
} // namespace

class Registration final : public QObject {
public:
    explicit Registration(QDialog &box) : owner(root(&box)), dialog(&box) {
        box.setAttribute(Qt::WA_DontShowOnScreen);
        box.setAttribute(Qt::WA_DeleteOnClose, false);
        box.installEventFilter(this);
        stack.append(this);
    }
    ~Registration() override { stack.removeOne(this); }

    bool eventFilter(QObject *, QEvent *event) override {
        // 隐藏状态下调用 QWidget::close() 不保证发出 finished，显式转为拒绝。
        if (event->type() != QEvent::Close || !dialog)
            return false;
        event->ignore();
        if (!dialog->property("webLocked").toBool())
            dialog->reject();
        return true;
    }

    QPointer<QWidget> owner;
    QPointer<QDialog> dialog;
};

QDialog *current(QWidget *owner) {
    const auto *window = root(owner);
    for (auto it = stack.crbegin(); it != stack.crend(); ++it) {
        if (window && (*it)->owner == window && (*it)->dialog)
            return (*it)->dialog;
    }
    return nullptr;
}

void cancel(QWidget *owner) {
    auto *dialog = current(owner);
    if (dialog && !dialog->property("webLocked").toBool())
        dialog->reject();
}

bool canClose(QWidget *owner) {
    const auto *window = root(owner);
    for (const auto *entry : std::as_const(stack)) {
        if (entry->owner == window && entry->dialog && entry->dialog->property("webLocked").toBool())
            return false;
    }
    return true;
}

void shutdown(QWidget *owner) {
    auto *window = root(owner);
    if (!window || !canClose(window))
        return;
    window->setProperty("webClosing", true);
    // 逐层拒绝，以免内层退出后外层仍在等待已关闭的页面。
    for (auto it = stack.crbegin(); it != stack.crend(); ++it) {
        if ((*it)->owner == window && (*it)->dialog)
            (*it)->dialog->reject();
    }
}

int exec(QDialog &box) {
    if (QCoreApplication::closingDown() || root(&box)->property("webClosing").toBool())
        return QDialog::Rejected;
    Registration entry(box);
    QEventLoop loop;
    box.setResult(QDialog::Rejected);
    QObject::connect(&box, &QDialog::finished, &loop, &QEventLoop::quit);
    QObject::connect(&box, &QObject::destroyed, &loop, &QEventLoop::quit);
    // 禁用 QDialog::exec 的原生显示流程。当前层只接受页面发回的控件动作。
    loop.exec();
    return entry.dialog && entry.owner && !entry.owner->property("webClosing").toBool()
               ? box.result()
               : int(QDialog::Rejected);
}

namespace {
QLabel *description(const QString &text) {
    auto *label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QHBoxLayout *buttons(QDialog &box, bool ask) {
    auto *row = new QHBoxLayout;
    row->addStretch();
    if (ask) {
        auto *cancel = new QPushButton("取消");
        row->addWidget(cancel);
        QObject::connect(cancel, &QPushButton::clicked, &box, &QDialog::reject);
    }
    auto *ok = new QPushButton(ask ? "确认" : "确定");
    ok->setObjectName("primary");
    row->addWidget(ok);
    QObject::connect(ok, &QPushButton::clicked, &box, [&box] {
        box.setProperty("webConfirmed", true);
        box.accept();
    });
    return row;
}

Button prompt(QWidget *parent, const QString &title, const QString &text, int choices, Button fallback) {
    QDialog box(parent);
    box.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&box);
    layout->addWidget(description(text));
    const bool ask = choices & Yes;
    layout->addLayout(buttons(box, ask));
    // 写设备等敏感动作必须由当前表单的确认按钮触发。退出循环、拒绝和关闭都不能批准。
    if (exec(box) == QDialog::Accepted && box.property("webConfirmed").toBool())
        return ask ? Yes : Ok;
    return fallback == Cancel ? Cancel : No;
}

bool input(QWidget *parent, const QString &title, const QString &label, QWidget &field, bool *ok) {
    QDialog box(parent);
    box.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&box);
    layout->addWidget(description(label));
    layout->addWidget(&field);
    layout->addLayout(actions(box));
    const bool accepted = exec(box) == QDialog::Accepted;
    // 输入控件属于调用者，先解除父子关系再析构临时表单。
    field.setParent(nullptr);
    if (ok)
        *ok = accepted;
    return accepted;
}
} // namespace

QHBoxLayout *actions(QDialog &box) {
    return buttons(box, true);
}

Button information(QWidget *parent, const QString &title, const QString &text) {
    return prompt(parent, title, text, Ok, Cancel);
}
Button warning(QWidget *parent, const QString &title, const QString &text, int choices, Button fallback) {
    return prompt(parent, title, text, choices, fallback);
}
Button question(QWidget *parent, const QString &title, const QString &text, int choices, Button fallback) {
    return prompt(parent, title, text, choices, fallback);
}

QString getText(QWidget *parent, const QString &title, const QString &label, QLineEdit::EchoMode mode,
                const QString &value, bool *ok) {
    QLineEdit field(value);
    field.setEchoMode(mode);
    return input(parent, title, label, field, ok) ? field.text() : QString{};
}

int getInt(QWidget *parent, const QString &title, const QString &label, int value, int min, int max, int step,
           bool *ok) {
    QSpinBox field;
    field.setRange(min, max);
    field.setSingleStep(step);
    field.setValue(value);
    return input(parent, title, label, field, ok) ? field.value() : value;
}

QString getItem(QWidget *parent, const QString &title, const QString &label, const QStringList &items,
                int index, bool editable, bool *ok) {
    QComboBox field;
    field.setEditable(editable);
    field.addItems(items);
    field.setCurrentIndex(index);
    return input(parent, title, label, field, ok) ? field.currentText() : QString{};
}

int menu(QWidget *parent, const QString &title, const QStringList &labels, const QList<bool> &enabled) {
    QDialog box(parent);
    box.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&box);
    int selected = -1;
    for (int i = 0; i < labels.size(); ++i) {
        auto *button = new QPushButton(labels[i]);
        button->setEnabled(enabled.value(i, true));
        layout->addWidget(button);
        QObject::connect(button, &QPushButton::clicked, &box, [&, i] {
            selected = i;
            box.accept();
        });
    }
    return exec(box) == QDialog::Accepted ? selected : -1;
}

Progress::Progress(QWidget *parent, const QString &title, int maximum)
    : QDialog(parent), entry(std::make_unique<Registration>(*this)), total(qMax(1, maximum)) {
    setWindowTitle(title);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(status = description({}));
    auto *stop = new QPushButton("取消");
    layout->addWidget(stop);
    connect(stop, &QPushButton::clicked, this, &Progress::reject);
    lastUpdate.start();
}
Progress::~Progress() = default;

void Progress::reject() {
    cancelled = true;
    QDialog::reject();
}

void Progress::setValue(int value) {
    if (value >= total) {
        entry.reset();
        return;
    }
    if (value && lastUpdate.elapsed() < 40)
        return;
    lastUpdate.restart();
    const auto percent = 100LL * value / total;
    status->setText(QString("%1 / %2   ·   %3%").arg(value).arg(total).arg(percent));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
}
} // namespace WebDialog
