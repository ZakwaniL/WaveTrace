#include <cmath>
#include "window.h"
#include "widgets_p.h"
#include "web/web_dialog.h"

using namespace WorkbenchUi;

// 导出使用已解码帧或实际接收批次。搜索与显示格式沿用同一份事件模型。
void Workbench::setupLog() {
    viewMode = combo({"文本", "HEX", "DEC"});
    encoding = combo({"UTF-8", "GBK", "GB18030", "ASCII"});
    direction = combo({"全部", "RX", "TX", "MARK", "ERR"});
    for (auto c : {viewMode, encoding, direction})
        c->setParent(models);
    search = new QLineEdit(models);
    showRaw = new QCheckBox(models);
    model = new EventModel(this);
    model->mode = "文本";
    filter = new QSortFilterProxyModel(this);
    filter->setSourceModel(model);
    filter->setFilterKeyColumn(-1);
    auto refilter = [this] {
        auto term = QRegularExpression::escape(search->text());
        filter->setFilterRegularExpression(QRegularExpression("(?i)" + term));
        QVector<Event> list;
        for (auto &e : showRaw->isChecked() ? rawCache : visible)
            if (!direction->currentIndex() || e.dir == direction->currentText())
                list.append(e);
        model->reset(list);
    };
    connect(search, &QLineEdit::textChanged, this, [this](const QString &text) {
        filter->setFilterRegularExpression(
            QRegularExpression(QRegularExpression::escape(text), QRegularExpression::CaseInsensitiveOption));
    });
    connect(direction, &QComboBox::currentIndexChanged, this, [refilter] { refilter(); });
    connect(viewMode, &QComboBox::currentTextChanged, this, [this](QString s) {
        model->mode = s;
        model->resetData();
    });
    connect(encoding, &QComboBox::currentTextChanged, this, [this](QString s) {
        model->encoding = s;
        model->resetData();
        if (input)
            emit input->textChanged();
    });
    connect(showRaw, &QCheckBox::toggled, this, refilter);
}

QWidget *Workbench::editor() {
    auto w = card();
    auto l = new QVBoxLayout(w);
    l->setContentsMargins(12, 9, 12, 8);
    l->setSpacing(7);
    auto controls = row(l);
    controls->addWidget(format = combo({"文本", "HEX", "DEC"}));
    controls->addWidget(ending = combo({"无结尾", "CR", "LF", "CRLF"}));
    controls->addWidget(history = combo({}), 1);
    history->setPlaceholderText("发送历史");
    controls->addWidget(commands = combo({}), 1);
    commands->setPlaceholderText("常用命令");
    for (auto c : {history, commands}) {
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        c->setMinimumContentsLength(5);
    }
    auto keep = button("收藏");
    controls->addWidget(keep);
    auto remove = button("移除");
    controls->addWidget(remove);
    auto file = button("载入 BIN");
    controls->addWidget(file);
    controls->addWidget(loop = new QCheckBox("循环"));
    controls->addWidget(period = new QSpinBox);
    period->setRange(100, 60000);
    period->setValue(1000);
    period->setSuffix(" ms");
    auto line = row(l);
    line->addWidget(input = new QPlainTextEdit, 1);
    input->setFixedHeight(60);
    input->setPlaceholderText("输入文本、十六进制或十进制字节…");
    line->addWidget(sendBtn = button("发送\nCtrl+Enter", "primary"));
    sendBtn->setFixedSize(106, 60);
    l->addWidget(preview = new QLabel);
    preview->setObjectName("preview");
    preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto refresh = [this] {
        auto b = outgoing();
        preview->setText(b.isEmpty() && !input->toPlainText().isEmpty()
                             ? "输入无效，或超过 32 KB"
                             : QString("%1 字节    %2%3")
                                   .arg(b.size())
                                   .arg(hexBytes(b.left(48)), b.size() > 48 ? " …" : ""));
    };
    connect(input, &QPlainTextEdit::textChanged, this, refresh);
    connect(format, &QComboBox::currentIndexChanged, this, refresh);
    connect(ending, &QComboBox::currentIndexChanged, this, refresh);
    connect(loop, &QCheckBox::toggled, this, [this](bool on) {
        if (!on) {
            cycle.stop();
            return;
        }
        if (!link->ready() || replay || outgoing().isEmpty()) {
            loop->setChecked(false);
            notify("请先连接，并填入有效数据", true);
            return;
        }
        cycle.start(period->value());
    });
    connect(period, &QSpinBox::valueChanged, this, [this](int n) { cycle.setInterval(n); });
    connect(sendBtn, &QPushButton::clicked, this, &Workbench::transmit);
    connect(file, &QPushButton::clicked, this, [this] {
        auto path = QFileDialog::getOpenFileName(this, "载入二进制文件");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || f.size() > 32768) {
            notify("读取失败，单次最多 32 KB", true);
            return;
        }
        prepare(f.readAll());
    });
    connect(keep, &QPushButton::clicked, this, [this] {
        auto b = outgoing();
        if (b.isEmpty())
            return;
        auto n =
            WebDialog::getText(this, "收藏命令", "命令名称", QLineEdit::Normal, input->toPlainText().left(20))
                .trimmed();
        if (!n.isEmpty())
            storeCombo(commands, n, b, 100);
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (commands->currentIndex() >= 0)
            commands->removeItem(commands->currentIndex());
    });
    for (auto c : {commands, history})
        connect(c, &QComboBox::activated, this, [this, c](int i) { prepare(c->itemData(i).toByteArray()); });
    refresh();
    return w;
}
QByteArray Workbench::outgoing() const {
    QByteArray b;
    if (!parseBytes(input->toPlainText(), format->currentText(), encoding->currentText(), b))
        return {};
    b += tails.value(ending->currentIndex());
    return b.size() > 32768 ? QByteArray() : b;
}
void Workbench::prepare(const QByteArray &b) {
    if (b.isEmpty() || b.size() > 32768 || replay) {
        notify("回放只读，或字节长度超出 1–32768", true);
        return;
    }
    loop->setChecked(false);
    senderOpen = true;
    format->setCurrentText("HEX");
    ending->setCurrentIndex(0);
    input->setPlainText(hexBytes(b));
    navigate(Terminal);
    notify("已填入发送区，请检查后手动发送");
}
// 终端、仪表盘、Modbus 和自动化统一从这里发送。离线回放必须在此处被拦截。
bool Workbench::dispatch(const QByteArray &data) {
    if (replay || !link->ready()) {
        notify("未连接或正在只读回放，已阻止发送", true);
        return false;
    }
    return link->send(data);
}
void Workbench::transmit() {
    auto b = outgoing();
    if (dispatch(b))
        storeCombo(history, hexBytes(b.left(18)) + (b.size() > 18 ? " …" : ""), b, 20);
}

void Workbench::exportLog() {
    auto path = QFileDialog::getSaveFileName(this, "导出当前日志", "console.txt", "文本 (*.txt)");
    if (path.isEmpty())
        return;
    QByteArray data;
    for (int i = 0; i < filter->rowCount(); i++) {
        auto &e = model->at(filter->mapToSource(filter->index(i, 0)).row());
        data +=
            (fmtTime(e.time) + "  " + e.dir + "  " + model->display(e) + "   " + e.note + "\r\n").toUtf8();
    }
    QString error;
    if (!atomicWrite(path, data, error))
        notify(error, true);
    else
        notify("日志已保存到 " + path);
}
