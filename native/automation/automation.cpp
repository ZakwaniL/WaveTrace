#include "automation.h"
#include "web/web_dialog.h"

#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <functional>

namespace {
enum Action { SendText, SendHex, WaitText, WaitHex, CheckField, Delay };
const QStringList actionNames{"发送文本", "发送 HEX", "等待文本", "等待 HEX", "字段断言", "延时"};
const QStringList columns{"操作", "内容 / 字段", "可选回包 / 断言", "超时 ms", "重试"};
constexpr int stepLimit = 128, recordLimit = 50000;
constexpr qsizetype bufferLimit = 65536;

QByteArray payload(QString s, bool hex) {
    if (hex) {
        s.remove(QRegularExpression("\\s+"));
        if (s.size() % 2 || s.contains(QRegularExpression("[^0-9A-Fa-f]")))
            return {};
        return QByteArray::fromHex(s.toLatin1());
    }
    QString out;
    for (int i = 0; i < s.size(); ++i) {
        auto c = s.at(i);
        if (c == '\\' && i + 1 < s.size()) {
            auto next = s.at(i + 1);
            if (next == 'n')
                c = '\n';
            else if (next == 'r')
                c = '\r';
            else if (next == 't')
                c = '\t';
            else if (next != '\\') {
                out += c;
                continue;
            }
            ++i;
        }
        out += c;
    }
    return out.toUtf8();
}
struct Expectation {
    QString op;
    double lo = 0, hi = 0;
    bool parse(QString s) {
        static const QString num = R"(([+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?))";
        static const QRegularExpression compare("^(<=|>=|==|!=|<|>|=)?\\s*" + num + "$");
        static const QRegularExpression range("^\\[\\s*" + num + "\\s*,\\s*" + num + "\\s*\\]$");
        s = s.trimmed();
        auto m = compare.match(s);
        if (m.hasMatch()) {
            op = m.captured(1);
            lo = m.captured(2).toDouble();
            return std::isfinite(lo);
        }
        m = range.match(s);
        if (!m.hasMatch())
            return false;
        op = "between";
        lo = m.captured(1).toDouble();
        hi = m.captured(2).toDouble();
        return std::isfinite(lo) && std::isfinite(hi) && lo <= hi;
    }
    bool matches(double v) const {
        if (!std::isfinite(v))
            return false;
        if (op == "between")
            return v >= lo && v <= hi;
        if (op == "<")
            return v < lo;
        if (op == ">")
            return v > lo;
        if (op == "<=")
            return v <= lo;
        if (op == ">=")
            return v >= lo;
        if (op == "!=")
            return v != lo;
        return v == lo;
    }
};
struct Step {
    int action = 0;
    QString arg, expected;
    int timeout = 1000, retries = 0;
    QByteArray outgoing, reply;
    Expectation numeric;
    QString validate() {
        if (timeout < 1 || timeout > 600000 || retries < 0 || retries > 10)
            return "超时范围 1–600000 ms，重试范围 0–10";
        if (arg.size() > 4096 || expected.size() > 4096)
            return "内容或预期过长，最多 4096 字符";
        if (action == Delay) {
            bool ok = false;
            int duration = arg.toInt(&ok);
            if (!ok || duration < 1 || duration > 600000)
                return "延时内容请输入 1–600000 毫秒";
            timeout = duration;
            retries = 0;
        } else if (action == CheckField) {
            if (arg.trimmed().isEmpty() || !numeric.parse(expected))
                return "请输入字段名和比较条件，例如 >=3 或 [3.1,3.5]";
        } else {
            const bool hex = action == SendHex || action == WaitHex;
            const bool send = action == SendText || action == SendHex;
            if (send)
                outgoing = payload(arg, hex);
            reply = payload(send ? expected : arg, hex);
            if ((send && outgoing.isEmpty()) || ((!send || !expected.isEmpty()) && reply.isEmpty()))
                return "内容不能为空，HEX 请用完整字节";
        }
        return {};
    }
};
QByteArray csvRow(const QStringList &cells) {
    QByteArray line;
    for (QString s : cells) {
        if (!line.isEmpty())
            line += ',';
        if (!s.isEmpty() && QString("=+-@\t\r\n").contains(s[0]))
            s.prepend('\'');
        line += '"' + s.replace("\"", "\"\"").toUtf8() + '"';
    }
    return line + "\r\n";
}
QSpinBox *spin(int min, int max, int value) {
    auto *s = new QSpinBox;
    s->setRange(min, max);
    s->setValue(value);
    return s;
}
QPushButton *actionButton(QBoxLayout *bar, const QString &label, std::function<void()> fn) {
    auto *b = new QPushButton(label);
    bar->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, b, [fn = std::move(fn)] { fn(); });
    return b;
}
struct Matcher {
    QByteArray pending;
    bool accept(const QByteArray &needle, const QByteArray &incoming) {
        if (needle.isEmpty())
            return false;
        pending += incoming;
        auto i = pending.indexOf(needle);
        if (i >= 0) {
            pending.remove(0, i + needle.size());
            if (pending.size() > bufferLimit)
                pending = pending.right(bufferLimit);
            return true;
        }
        if (pending.size() > bufferLimit)
            pending = pending.right(bufferLimit);
        return false;
    }
};
} // namespace

struct AutomationPanel::Impl {
    AutomationPanel *q;
    QWidget *editor;
    QTableWidget *steps;
    QPlainTextEdit *log;
    QLineEdit *station, *serial, *pattern, *reply;
    QSpinBox *rounds, *interval, *replyLimit, *replyGap;
    QCheckBox *keepGoing, *hex;
    QPushButton *run, *stop, *arm;
    QLabel *summary, *replyStatus;
    QTimer timer;
    QElapsedTimer attemptClock, replyClock, totalClock;
    QTextEdit *help;
    QList<Step> plan;
    Matcher matcher, autoMatcher;
    QByteArray trigger, answer;
    QStringList reportHeader{"时间", "工位", "序列号", "轮次", "步骤",        "尝试",
                             "操作", "内容", "预期",   "结果", "实际 / 说明", "耗时 ms"};
    QList<QStringList> report;
    int index = 0, round = 0, attempt = 0, passed = 0, failed = 0, sent = 0;
    bool running = false, armed = false, roundFailed = false;
    enum Phase { Between, Waiting, Retrying, Sleeping } phase = Between;
    explicit Impl(AutomationPanel *parent) : q(parent) {
        auto *layout = new QVBoxLayout(parent);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *tabs = new QTabWidget;
        auto *splitter = new QSplitter(Qt::Vertical);
        auto *bottom = new QWidget;
        auto *b = new QVBoxLayout(bottom);
        b->setContentsMargins(0, 4, 0, 0);
        auto *bar = new QHBoxLayout;
        summary = new QLabel("就绪");
        summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        bar->addWidget(summary, 1);
        actionButton(bar, "导出报告", [this] { exportReport(); });
        actionButton(bar, "清空结果", [this] {
            if (running || armed)
                return;
            if (!report.isEmpty() &&
                WebDialog::question(q, "清空结果", "清除本次会话中全部测试结果？") != WebDialog::Yes)
                return;
            report.clear();
            log->clear();
            summary->setText("就绪");
        });
        b->addLayout(bar);
        log = new QPlainTextEdit;
        log->setReadOnly(true);
        log->setMaximumBlockCount(800);
        log->setLineWrapMode(QPlainTextEdit::NoWrap);
        log->setMinimumHeight(68);
        log->setPlaceholderText("运行后查看各步骤的实测值与耗时。报告保留至关闭程序。");
        b->addWidget(log, 1);
        splitter->addWidget(tabs);
        splitter->addWidget(bottom);
        splitter->setSizes({360, 140});
        splitter->setChildrenCollapsible(false);
        layout->addWidget(splitter, 1);
        tabs->addTab(makeEditor(), "测试序列");
        tabs->addTab(makeResponder(), "自动应答");
        help = new QTextEdit;
        help->setReadOnly(true);
        help->setPlainText(
            "测试序列\n"
            "• 双击单元格编辑。发送文本支持 \\r、\\n、\\t 和 \\\\ 转义。HEX 使用空格分隔或连续字节。\n"
            "• "
            "“发送”可在第三列填写同格式的预期回包。留空仅提交发送，不判定设备应答。超时重试会重复发送，请仅用"
            "于可重复执行的指令。\n"
            "• “等待”在第二列填写预期内容，按接收字节连续匹配，允许跨批次。等待和断言的重试只重新等待。\n"
            "• “字段断言”对进入步骤后首个含指定字段的有效采样作比较。示例：Voltage 与 [3.0,3.6] 或 "
            ">=3。使用正确的协议解析模式。\n"
            "• “延时”在第二列输入毫秒数。每轮从第一步开始，可配置失败停止或继续执行。工位和序列号会写入 "
            "CSV。\n"
            "• 回显测试需要目标设备支持原样返回数据。电源监测需要解析出 Voltage 与 Undervoltage 字段。"
            "开始测试前请核对设备和发送内容。\n\n"
            "自动应答\n"
            "• "
            "手动启用后，仅对收到且匹配的字节应答。每批最多一次，受间隔与总数限制。与序列运行互斥，断开连接后"
            "需重新启用。");
        tabs->addTab(help, "使用说明");
        timer.setSingleShot(true);
        timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer, &QTimer::timeout, parent, [this] {
            if (!running)
                return;
            if (phase == Waiting)
                finish(false, QString("超时，最近字节 %1")
                                  .arg(QString::fromLatin1(matcher.pending.right(32).toHex(' '))));
            else if (phase == Sleeping)
                finish(true, "延时结束");
            else
                begin();
        });
        setPreset(0);
        controls();
    }
    QWidget *makeEditor() {
        auto *page = new QWidget;
        auto *outer = new QVBoxLayout(page);
        auto *top = new QHBoxLayout;
        station = new QLineEdit("A01");
        station->setMaxLength(40);
        station->setMaximumWidth(98);
        serial = new QLineEdit;
        serial->setMaxLength(80);
        serial->setPlaceholderText("产品序列号");
        rounds = spin(1, 10000, 1);
        interval = spin(10, 60000, 100);
        run = actionButton(top, "开始测试", [this] { start(); });
        stop = actionButton(top, "停止", [this] { halt(); });
        top->addWidget(new QLabel("工位"));
        top->addWidget(station);
        top->addWidget(new QLabel("SN"));
        top->addWidget(serial, 1);
        top->addWidget(new QLabel("轮数"));
        top->addWidget(rounds);
        top->addWidget(new QLabel("间隔 ms"));
        top->addWidget(interval);
        outer->addLayout(top);
        editor = new QWidget;
        auto *layout = new QVBoxLayout(editor);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QHBoxLayout;
        actionButton(bar, "新增", [this] {
            if (steps->rowCount() >= stepLimit)
                return;
            addRow(SendText, "PING\\r\\n", "", 1000, 0);
            steps->setCurrentCell(steps->rowCount() - 1, 1);
        });
        actionButton(bar, "移除", [this] {
            if (steps->currentRow() >= 0)
                steps->removeRow(steps->currentRow());
        });
        actionButton(bar, "上移", [this] { move(-1); });
        actionButton(bar, "下移", [this] { move(1); });
        auto *examples = new QComboBox;
        examples->addItems({"加载示例…", "回显测试", "电源监测"});
        QObject::connect(examples, &QComboBox::activated, q, [this, examples](int idx) {
            if (idx && WebDialog::question(q, "加载示例", "替换当前编辑中的步骤？") == WebDialog::Yes)
                setPreset(idx - 1);
            examples->setCurrentIndex(0);
        });
        bar->addWidget(examples);
        bar->addStretch();
        keepGoing = new QCheckBox("失败后继续");
        bar->addWidget(keepGoing);
        layout->addLayout(bar);
        steps = new QTableWidget(0, columns.size());
        steps->setHorizontalHeaderLabels(columns);
        steps->setSelectionBehavior(QAbstractItemView::SelectRows);
        steps->setSelectionMode(QAbstractItemView::SingleSelection);
        steps->verticalHeader()->setDefaultSectionSize(38);
        steps->setColumnWidth(0, 122);
        steps->setColumnWidth(3, 94);
        steps->setColumnWidth(4, 65);
        steps->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        steps->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        layout->addWidget(steps, 1);
        outer->addWidget(editor, 1);
        return page;
    }
    QWidget *makeResponder() {
        auto *page = new QWidget;
        auto *f = new QFormLayout(page);
        pattern = new QLineEdit("PING");
        reply = new QLineEdit("PONG\\r\\n");
        pattern->setMaxLength(4096);
        reply->setMaxLength(4096);
        hex = new QCheckBox("收发均使用 HEX");
        replyLimit = spin(1, 1000, 10);
        replyGap = spin(100, 60000, 500);
        f->addRow("收到包含", pattern);
        f->addRow("回复内容", reply);
        f->addRow(hex);
        f->addRow("最多应答次数", replyLimit);
        f->addRow("最短间隔 ms", replyGap);
        auto *bar = new QHBoxLayout;
        arm = actionButton(bar, "启用应答", [this] { toggleResponder(); });
        replyStatus = new QLabel("已停用");
        bar->addWidget(replyStatus);
        bar->addStretch();
        f->addRow(bar);
        return page;
    }
    void addRow(int action, const QString &arg, const QString &expected, int timeout, int retries) {
        int r = steps->rowCount();
        steps->insertRow(r);
        auto *combo = new QComboBox;
        combo->addItems(actionNames);
        combo->setCurrentIndex(action);
        steps->setCellWidget(r, 0, combo);
        steps->setItem(r, 1, new QTableWidgetItem(arg));
        steps->setItem(r, 2, new QTableWidgetItem(expected));
        steps->setItem(r, 3, new QTableWidgetItem(QString::number(timeout)));
        steps->setItem(r, 4, new QTableWidgetItem(QString::number(retries)));
    }
    void setPreset(int index) {
        steps->setRowCount(0);
        if (!index) {
            addRow(SendText, "PING\\r\\n", "PING", 1000, 0);
            addRow(Delay, "100", "", 1000, 0);
            addRow(SendHex, "AA 55 20 01", "AA 55 20 01", 1000, 0);
        } else {
            addRow(CheckField, "Voltage", "[3,3.6]", 1000, 0);
            addRow(CheckField, "Undervoltage", "==0", 1000, 0);
        }
        steps->setCurrentCell(0, 1);
    }
    QComboBox *typeAt(int i) const { return static_cast<QComboBox *>(steps->cellWidget(i, 0)); }
    void move(int delta) {
        int i = steps->currentRow(), j = i + delta;
        if (i < 0 || j < 0 || j >= steps->rowCount())
            return;
        int old = typeAt(i)->currentIndex();
        typeAt(i)->setCurrentIndex(typeAt(j)->currentIndex());
        typeAt(j)->setCurrentIndex(old);
        for (int col = 1; col < 5; ++col) {
            auto *a = steps->takeItem(i, col);
            auto *b = steps->takeItem(j, col);
            steps->setItem(i, col, b);
            steps->setItem(j, col, a);
        }
        steps->setCurrentCell(j, 1);
    }
    void controls() {
        bool editable = !running && !armed;
        run->setEnabled(editable);
        stop->setEnabled(!editable);
        editor->setEnabled(editable);
        station->setEnabled(editable);
        serial->setEnabled(editable);
        rounds->setEnabled(editable);
        interval->setEnabled(editable);
        for (QWidget *c : QList<QWidget *>{pattern, reply, hex, replyLimit, replyGap})
            c->setEnabled(editable);
        arm->setEnabled(!running);
        arm->setText(armed ? "停用应答" : "启用应答");
    }
    void appendReport(const QString &action, const QString &arg, const QString &expected,
                      const QString &result, const QString &detail, qint64 ms, int stepNo, int attemptNo) {
        QString timestamp = QDateTime::currentDateTime().toString(Qt::ISODateWithMs);
        QStringList row{timestamp,
                        station->text(),
                        serial->text(),
                        QString::number(round + 1),
                        QString::number(stepNo),
                        QString::number(attemptNo),
                        action,
                        arg,
                        expected,
                        result,
                        detail,
                        QString::number(ms)};
        if (report.size() < recordLimit)
            report.append(row);
        log->appendPlainText(QString("%1   R%2 · %3   %4   %5   %6   %7 ms")
                                 .arg(timestamp.mid(11, 12))
                                 .arg(round + 1)
                                 .arg(stepNo)
                                 .arg(result, action, detail)
                                 .arg(ms));
    }
    void reject(const QString &text) {
        summary->setText(text);
        summary->setToolTip(text);
        emit q->message(text, true);
    }
    void start() {
        if (running || armed)
            return;
        plan.clear();
        int budget = 1;
        if (!steps->rowCount())
            return reject("请先添加测试步骤");
        for (int i = 0; i < steps->rowCount(); ++i) {
            Step s;
            s.action = typeAt(i)->currentIndex();
            s.arg = steps->item(i, 1)->text();
            s.expected = steps->item(i, 2)->text();
            bool ok = false;
            s.timeout = steps->item(i, 3)->text().toInt(&ok);
            if (!ok)
                s.timeout = -1;
            s.retries = steps->item(i, 4)->text().toInt(&ok);
            if (!ok)
                s.retries = -1;
            auto why = s.validate();
            if (!why.isEmpty()) {
                steps->setCurrentCell(i, 1);
                return reject(QString("步骤 %1 · %2").arg(i + 1).arg(why));
            }
            budget += s.retries + 1;
            plan << s;
        }
        if (report.size() + rounds->value() * budget > recordLimit)
            return reject("报告将超过 50000 行，请先导出并清空结果或减少轮数");
        index = round = attempt = passed = failed = 0;
        roundFailed = false;
        running = true;
        totalClock.start();
        controls();
        matcher.pending.clear();
        begin();
    }
    void begin() {
        if (!running)
            return;
        const auto &s = plan[index];
        ++attempt;
        steps->setCurrentCell(index, 1);
        summary->setText(QString("第 %1 / %2 轮    步骤 %3 / %4    第 %5 次")
                             .arg(round + 1)
                             .arg(rounds->value())
                             .arg(index + 1)
                             .arg(plan.size())
                             .arg(attempt));
        attemptClock.start();
        phase = s.action == Delay ? Sleeping : Waiting;
        timer.start(s.timeout);
        if (!s.outgoing.isEmpty()) {
            matcher.pending.clear();
            const bool immediate = s.reply.isEmpty();
            emit q->sendRequested(s.outgoing);
            if (running && phase == Waiting && immediate)
                finish(true, "已提交，不检查回包");
        } else if (!s.reply.isEmpty() && matcher.accept(s.reply, {}))
            finish(true, "匹配上一批剩余字节");
    }
    void finish(bool ok, const QString &detail) {
        if (!running || !(phase == Waiting || phase == Sleeping))
            return;
        timer.stop();
        const auto &s = plan[index];
        bool retry = !ok && attempt <= s.retries;
        appendReport(actionNames[s.action], s.arg, s.expected,
                     ok      ? "PASS"
                     : retry ? "RETRY"
                             : "FAIL",
                     detail, attemptClock.elapsed(), index + 1, attempt);
        if (retry) {
            phase = Retrying;
            matcher.pending.clear();
            timer.start(interval->value());
            return;
        }
        if (!ok)
            roundFailed = true;
        ++index;
        attempt = 0;
        if (index == plan.size() || (!ok && !keepGoing->isChecked())) {
            if (roundFailed)
                ++failed;
            else
                ++passed;
            appendReport("轮次结果", "", "", roundFailed ? "FAIL" : "PASS",
                         QString("通过 %1 轮，失败 %2 轮").arg(passed).arg(failed), totalClock.elapsed(), 0,
                         0);
            if ((!ok && !keepGoing->isChecked()) || round + 1 == rounds->value()) {
                running = false;
                controls();
                auto text = QString("结束    通过 %1 轮    失败 %2 轮    共 %3 ms")
                                .arg(passed)
                                .arg(failed)
                                .arg(totalClock.elapsed());
                summary->setText(text);
                emit q->message(text, failed > 0);
                return;
            }
            ++round;
            index = 0;
            roundFailed = false;
            matcher.pending.clear();
        }
        phase = Between;
        timer.start(index == 0 ? interval->value() : 10);
    }
    void feed(const QByteArray &raw) {
        if (raw.isEmpty())
            return;
        if (armed && autoMatcher.accept(trigger, raw)) {
            autoMatcher.pending.clear();
            if (!replyClock.isValid() || replyClock.elapsed() >= replyGap->value()) {
                ++sent;
                replyClock.start();
                appendReport("自动应答", pattern->text(), reply->text(), "TX",
                             QString("提交 %1 字节").arg(answer.size()), 0, 0, sent);
                replyStatus->setText(QString("已提交 %1 / %2").arg(sent).arg(replyLimit->value()));
                emit q->sendRequested(answer);
                if (armed && sent >= replyLimit->value())
                    halt();
            }
        }
        if (!running)
            return;
        const auto &s = plan[index];
        if (phase == Waiting && !s.reply.isEmpty()) {
            if (matcher.accept(s.reply, raw))
                finish(true, "匹配 " + QString::fromLatin1(s.reply.left(32).toHex(' ').toUpper()));
        } else {
            matcher.pending += raw;
            if (matcher.pending.size() > bufferLimit)
                matcher.pending = matcher.pending.right(bufferLimit);
        }
    }
    void sample(const QMap<QString, double> &v) {
        if (!running || phase != Waiting)
            return;
        auto &s = plan[index];
        if (s.action != CheckField || !v.contains(s.arg))
            return;
        double actual = v.value(s.arg);
        finish(s.numeric.matches(actual),
               QString("%1 = %2   预期 %3").arg(s.arg, QString::number(actual, 'g', 12), s.expected));
    }
    void halt() {
        timer.stop();
        if (running) {
            appendReport("中止", "", "", "STOP", "手动停止或连接中断", totalClock.elapsed(), index + 1,
                         attempt);
            summary->setText("测试已停止");
        }
        if (armed)
            replyStatus->setText(QString("已停用，共提交 %1 次").arg(sent));
        running = armed = false;
        matcher.pending.clear();
        autoMatcher.pending.clear();
        controls();
    }
    void toggleResponder() {
        if (armed) {
            halt();
            return;
        }
        if (running)
            return;
        trigger = payload(pattern->text(), hex->isChecked());
        answer = payload(reply->text(), hex->isChecked());
        if (trigger.isEmpty() || answer.isEmpty())
            return reject("应答内容无效，请填写完整的文本或 HEX");
        if (report.size() + replyLimit->value() > recordLimit)
            return reject("请先导出并清空结果");
        autoMatcher.pending.clear();
        replyClock.invalidate();
        round = sent = 0;
        armed = true;
        controls();
        replyStatus->setText("已启用，等待匹配字节");
    }
    void exportReport() {
        if (report.isEmpty())
            return reject("暂无运行记录");
        auto name = QString("test-%1.csv").arg(QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss"));
        auto path = QFileDialog::getSaveFileName(q->window(), "保存测试报告", name, "CSV (*.csv)");
        if (path.isEmpty())
            return;
        QSaveFile file(path);
        bool ok = file.open(QIODevice::WriteOnly);
        auto write = [&](const QByteArray &s) {
            if (ok)
                ok = file.write(s) == s.size();
        };
        write("\xef\xbb\xbf");
        write(csvRow(reportHeader));
        for (auto &r : report)
            write(csvRow(r));
        if (!ok || !file.commit())
            return reject("保存失败：" + file.errorString());
        emit q->message(QString("已导出 %1 条测试记录").arg(report.size()), false);
    }
};

AutomationPanel::AutomationPanel(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {}
AutomationPanel::~AutomationPanel() = default;
void AutomationPanel::stop() {
    d->halt();
}
void AutomationPanel::feed(const QByteArray &raw) {
    d->feed(raw);
}
void AutomationPanel::sample(const QMap<QString, double> &fields) {
    d->sample(fields);
}
QJsonObject AutomationPanel::settings() const {
    QJsonArray steps;
    for (int i = 0; i < d->steps->rowCount(); ++i) {
        QJsonArray row{d->typeAt(i)->currentIndex()};
        for (int c = 1; c < 5; ++c)
            row.append(d->steps->item(i, c)->text());
        steps.append(row);
    }
    return {{"steps", steps},
            {"rounds", d->rounds->value()},
            {"interval", d->interval->value()},
            {"station", d->station->text()},
            {"continue", d->keepGoing->isChecked()},
            {"pattern", d->pattern->text()},
            {"reply", d->reply->text()},
            {"hex", d->hex->isChecked()},
            {"limit", d->replyLimit->value()},
            {"gap", d->replyGap->value()}};
}
void AutomationPanel::setSettings(const QJsonObject &o) {
    stop();
    d->station->setText(o["station"].toString("A01"));
    d->serial->clear();
    d->rounds->setValue(o["rounds"].toInt(1));
    d->interval->setValue(o["interval"].toInt(100));
    d->keepGoing->setChecked(o["continue"].toBool(false));
    d->steps->setRowCount(0);
    if (!o["steps"].isArray())
        d->setPreset(0);
    else
        for (const auto e : o["steps"].toArray()) {
            auto row = e.toArray();
            if (d->steps->rowCount() >= stepLimit)
                break;
            if (row.size() != 5 || row.at(0).toInt(-1) < 0 || row.at(0).toInt() > Delay)
                continue;
            d->addRow(row.at(0).toInt(), row.at(1).toString(), row.at(2).toString(), 1000, 0);
            for (int col = 3; col <= 4; ++col)
                d->steps->item(d->steps->rowCount() - 1, col)->setText(row.at(col).toVariant().toString());
        }
    d->pattern->setText(o["pattern"].toString("PING"));
    d->reply->setText(o["reply"].toString("PONG\\r\\n"));
    d->hex->setChecked(o["hex"].toBool());
    d->replyLimit->setValue(o["limit"].toInt(10));
    d->replyGap->setValue(o["gap"].toInt(500));
}
bool automationSelfTest(QString *error) {
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (payload("AT\\r\\n", false) != "AT\r\n" ||
        payload("AA 00 fe", true) != QByteArray::fromHex("aa00fe") || !payload("0F 2", true).isEmpty())
        return fail("测试报文编码失败");
    Expectation expect;
    if (!expect.parse("[2.8, 3.60]") || !expect.matches(2.8) || expect.matches(2.78) ||
        !expect.parse(">= -1.5e2") || !expect.matches(-150) || expect.matches(-152) || expect.parse(">a"))
        return fail("字段比较失败");
    Matcher m;
    if (m.accept("PONG", "abcPO") || !m.accept("PONG", "NG123") || !m.accept("123", {}))
        return fail("分批匹配失败");
    if (qobject_cast<QApplication *>(QCoreApplication::instance())) {
        AutomationPanel panel;
        int sent = 0;
        QByteArray last;
        QObject::connect(&panel, &AutomationPanel::sendRequested, [&](const QByteArray &b) {
            ++sent;
            last = b;
        });
        auto click = [&](QString text) {
            for (auto *b : panel.findChildren<QPushButton *>())
                if (b->text() == text) {
                    b->click();
                    return true;
                }
            return false;
        };
        QJsonObject o = panel.settings();
        o["steps"] = QJsonArray{QJsonArray{CheckField, "Voltage", ">=3", "1000", "0"}};
        panel.setSettings(o);
        if (sent || !click("开始测试"))
            return fail("测试启动无效");
        panel.sample({{"Voltage", 2.78}});
        auto *log = panel.findChild<QPlainTextEdit *>();
        if (!log || !log->toPlainText().contains("FAIL"))
            return fail("实测值未触发断言");
        panel.feed("PING");
        if (sent || !click("启用应答"))
            return fail("应答配置无效");
        panel.feed("PI");
        panel.feed("NG");
        panel.stop();
        panel.feed("PING");
        if (sent != 1 || last != "PONG\r\n")
            return fail("应答计数错误");
        o["steps"] = QJsonArray{QJsonArray{SendText, "TEST\\r\\n", "OK", "1000", "0"}};
        panel.setSettings(o);
        if (!click("开始测试"))
            return fail("序列无法启动");
        panel.feed("O");
        panel.feed("K");
        if (sent != 2 || last != "TEST\r\n" || !log->toPlainText().contains("PASS"))
            return fail("发送与回包匹配失败");
    }
    return true;
}
