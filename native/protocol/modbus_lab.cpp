#include "protocol_p.h"

#include <QJsonArray>
#include <QSignalBlocker>

using namespace WaveProtocol;

namespace {
const QStringList areas{"coils", "discrete", "holding", "input"};

QString duration(double ms) {
    return ms < 0 ? QStringLiteral("—") : QString::number(ms, 'f', 2);
}
QJsonObject failure(const QString &error) {
    return {{"ok", false}, {"error", error}};
}
int integer(const QJsonObject &input, const QString &key, int fallback = -1) {
    return input.contains(key) ? input[key].toInt(-1) : fallback;
}
} // namespace

void ProtocolPanel::bindModbus(std::function<QJsonObject()> state, std::function<bool(const Bytes &)> send) {
    d->connection = std::move(state);
    d->slave.serialWrite = std::move(send);
}
void ProtocolPanel::feedModbusSerial(const Bytes &data) {
    d->slave.feed(data);
}
void ProtocolPanel::stopModbus(bool serialOnly) {
    stopPolling();
    if (d->slave.running() && (!serialOnly || d->slave.serial())) {
        d->slave.stop();
        d->renderSlave();
    }
}

ModbusLine ProtocolPanel::Impl::serialLine() const {
    if (!connection) return {};
    const auto config = connection();
    if (config["type"] != "serial" || !config["ready"].toBool() || config["replay"].toBool()) return {};
    const double bits = 1 + config["bits"].toString().toInt() + (config["parity"] == "N" ? 0 : 1) +
                        config["stop"].toString().toDouble();
    return {config["baud"].toString().toInt(), bits};
}
StationStats &ProtocolPanel::Impl::masterRow() {
    statsDirty = true;
    return masterStats[waitLink * 256 + waitUnit];
}

void ProtocolPanel::Impl::setupLab() {
    auto simulator = new QWidget;
    modbusTabs->addTab(simulator, "从站模拟");
    auto settings = new QVBoxLayout(simulator);
    auto first = row(settings);
    labeled(first, "封装", slaveLink);
    labeled(first, "站号", slaveUnit);
    first->addWidget(slaveBind);
    first->addWidget(slavePort);
    first->addStretch();
    slaveRun = action(first, "启动从站", true);
    auto second = row(settings);
    labeled(second, "应答延迟 ms", slaveDelay);
    labeled(second, "每 N 次丢弃一次", slaveSkip);
    second->addWidget(note("0 关闭  ·  1 全部超时"));
    second->addStretch();
    settings->addWidget(slaveStatus);
    auto edit = row(settings);
    slaveBank->setCurrentIndex(2);
    edit->addWidget(slaveBank);
    labeled(edit, "起始地址", slaveFirst);
    auto prev = action(edit, "上一组");
    auto next = action(edit, "下一组");
    edit->addStretch();
    edit->addWidget(slaveHint);
    settings->addWidget(slaveTable, 1);
    auto report = new QWidget;
    modbusTabs->addTab(report, "站点统计");
    auto summary = new QVBoxLayout(report);
    auto bar = row(summary);
    bar->addWidget(statsHint, 1);
    auto reset = action(bar, "清空统计");
    summary->addWidget(statsTable, 1);
    summary->addWidget(note("周期为同一站号相邻请求间隔。RTU 理论周期按实际请求、应答字节和两段帧间隔估算。"));
    statsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    connect(reset, &QPushButton::clicked, q, [this] { clearStats(); });
    connect(slaveLink, &QComboBox::currentIndexChanged, q, [this] { renderSlave(); });
    connect(slaveBind, &QComboBox::currentIndexChanged, q, [this] { renderSlave(); });
    connect(slaveRun, &QPushButton::clicked, q, [this] {
        if (slave.running()) {
            slave.stop();
            renderSlave();
            return;
        }
        const auto error = startSlave();
        if (!error.isEmpty()) slaveStatus->setText(error);
    });
    connect(slaveDelay, &QSpinBox::valueChanged, q, [this](int delay) { slave.delayMs = delay; });
    connect(slaveSkip, &QSpinBox::valueChanged, q, [this](int n) { slave.setDropInterval(n); });
    connect(prev, &QPushButton::clicked, q, [this] { slaveFirst->setValue(slaveFirst->value() - 16); });
    connect(next, &QPushButton::clicked, q, [this] {
        if (slaveFirst->value() <= 65519) slaveFirst->setValue(slaveFirst->value() + 16);
    });
    connect(slaveFirst, &QSpinBox::valueChanged, q, [this] { renderBank(); });
    connect(slaveBank, &QComboBox::currentIndexChanged, q, [this] { renderBank(); });
    connect(slaveTable, &QTableWidget::cellChanged, q, [this](int r, int c) {
        if (c != 2 || r < 0 || r >= slaveTable->rowCount()) return;
        const int area = slaveBank->currentIndex();
        const auto text = slaveTable->item(r, c)->text().trimmed();
        bool ok;
        const int value = text.toInt(&ok, text.startsWith("0x", Qt::CaseInsensitive) ? 16 : 10);
        if (ok && value >= 0 && value <= (area < 2 ? 1 : 65535)) {
            auto &bank = slave.banks[area];
            if (bank.isEmpty()) bank.resize(65536);
            bank[slaveFirst->value() + r] = quint16(value);
            renderBank();
        } else {
            renderBank();
            slaveHint->setText(area < 2 ? "未修改，请输入 0 或 1" : "未修改，请输入 0 – 65535");
        }
    });
    auto refresh = new QTimer(q);
    connect(refresh, &QTimer::timeout, q, [this] {
        if (slave.dirty) {
            renderSlave();
            renderBank();
        }
        if (slave.dirty || statsDirty) renderStats();
        slave.dirty = statsDirty = false;
    });
    refresh->start(240);
    renderSlave();
    renderStats();
    renderBank();
}

QString ProtocolPanel::Impl::startSlave() {
    if (!connection || connection()["replay"].toBool()) return "请先退出只读回放";
    const bool rtu = slaveLink->currentIndex() == 1;
    if (rtu && (pollTimer->isActive() || !waiting.isEmpty())) return "请先停止主站请求和轮询";
    if (rtu && connection()["bits"].toString() != "8") return "RTU 从站需要 8 位数据位";
    const auto error = slave.start(rtu ? RTU : TCP, slaveUnit->value(),
                                   slaveBind->currentIndex() ? "0.0.0.0" : "127.0.0.1", slavePort->value(),
                                   serialLine());
    if (error.isEmpty()) {
        if (rtu) q->setMode("modbus-rtu");
        renderSlave();
    }
    return error;
}

void ProtocolPanel::Impl::renderSlave() {
    const bool running = slave.running(), tcp = slaveLink->currentIndex() == 0;
    slaveLink->setEnabled(!running);
    slaveUnit->setEnabled(!running);
    slaveUnit->setRange(tcp ? 0 : 1, tcp ? 255 : 247);
    for (QWidget *widget : QList<QWidget *>{slaveBind, slavePort}) {
        widget->setVisible(tcp);
        widget->setEnabled(!running);
    }
    slaveRun->setText(running ? "停止从站" : "启动从站");
    modbusTabs->setTabText(1, running ? "从站模拟 · 运行中" : "从站模拟");
    if (running) {
        const auto state = tcp ? QString("监听中 · 客户端 %1").arg(slave.clients) : QStringLiteral("串口应答中");
        slaveStatus->setText(state + "   ·   " + slave.last);
    } else if (tcp) {
        slaveStatus->setText(slaveBind->currentIndex()
            ? "所有网卡均可访问和修改模拟值，仅在可信网络中使用。"
            : "在另一个窗口使用 TCP 客户端连接上述地址和端口，即可联调。");
    } else {
        slaveStatus->setText("使用终端已连接的 8 位串口，断开后自动停止。请关闭其他自动发送任务。");
    }
}

void ProtocolPanel::Impl::renderBank() {
    QSignalBlocker guard(slaveTable);
    const int area = slaveBank->currentIndex(), address = slaveFirst->value();
    const auto &bank = slave.banks[area];
    slaveTable->setProperty("webCommitScope", QString("%1/%2").arg(area).arg(address));
    slaveHint->setText(area < 2 ? "零基地址 · 输入 0 或 1 · 回车保存" : "零基地址 · 支持十进制和 0x · 回车保存");
    slaveTable->setRowCount(qMin(16, 65536 - address));
    for (int i = 0; i < slaveTable->rowCount(); ++i) {
        const int v = bank.value(address + i);
        cell(slaveTable, i, 0, QString::number(address + i));
        cell(slaveTable, i, 1, hnum(v, area < 2 ? 2 : 4));
        cell(slaveTable, i, 2, QString::number(v), true);
        cell(slaveTable, i, 3, QString::number(v >= 32768 ? v - 65536 : v));
    }
}

void ProtocolPanel::Impl::renderStats() {
    const auto line = serialLine();
    statsHint->setText(line.baud ? QString("RTU · %1 bps · 每字符 %2 位").arg(line.baud).arg(line.bits)
                                : "应答含异常响应，丢弃为模拟从站未应答次数");
    statsTable->setRowCount(int(masterStats.size() + slave.stats.size()));
    int r = 0;
    for (const auto *rows : {&masterStats, &slave.stats}) {
        for (auto it = rows->cbegin(); it != rows->cend(); ++it) {
            const auto &s = it.value();
            int c = 0;
            cell(statsTable, r, c++, rows == &masterStats ? "主站" : "从站");
            cell(statsTable, r, c++, mbModes[it.key() / 256].mid(7).toUpper());
            cell(statsTable, r, c++, QString::number(it.key() % 256));
            for (auto n : {s.requests, s.replies, s.exceptions, s.crc, s.timeouts, s.skipped})
                cell(statsTable, r, c++, QString::number(n));
            for (auto ms : {s.latency, s.cycle, s.theoretical})
                cell(statsTable, r, c++, duration(ms));
            ++r;
        }
    }
}

void ProtocolPanel::Impl::clearStats() {
    masterStats.clear();
    slave.clearStats();
    sent = good = bad = expired = 0;
    if (!waiting.isEmpty()) {
        masterRow().request();
        ++sent;
    } else {
        lastResult = {};
    }
    status->clear();
    renderStats();
}

QJsonObject ProtocolPanel::modbusStatus(bool values) const {
    QJsonArray stations;
    for (const auto *rows : {&d->masterStats, &d->slave.stats}) {
        for (auto it = rows->cbegin(); it != rows->cend(); ++it)
            stations.append(it->json(it.key() / 256, it.key() % 256, rows == &d->slave.stats));
    }
    const bool tcp = d->slaveLink->currentIndex() == 0;
    QJsonObject simulator{{"running",d->slave.running()}, {"transport",tcp ? "tcp" : "rtu"},
                          {"unit", d->slaveUnit->value()}, {"delayMs", d->slave.delayMs},
                          {"dropEvery", d->slave.dropEvery}, {"clients", d->slave.clients},
                          {"pending", d->slave.pending}};
    if (tcp) {
        simulator["bind"] = d->slaveBind->currentIndex() ? "0.0.0.0" : "127.0.0.1";
        simulator["port"] = d->slavePort->value();
    }
    auto last = d->lastResult;
    if (!values) {
        last.remove("values");
        last.remove("hex");
    }
    return {{"ok",true}, {"slave", simulator}, {"stations", stations}, {"last", last},
            {"polling", d->pollTimer->isActive()}, {"pending", !d->waiting.isEmpty()}};
}

QJsonObject ProtocolPanel::modbusCommand(const QJsonObject &input) {
    return d->command(input);
}

QJsonObject ProtocolPanel::Impl::command(const QJsonObject &input) {
    const auto op = input["action"].toString();
    const auto transport = input["transport"].toString();
    if (op == "status") return q->modbusStatus();
    if (op == "stop") {
        q->stopModbus();
        return q->modbusStatus();
    }
    if (op == "clear") {
        clearStats();
        return q->modbusStatus();
    }
    if (op == "read" || op == "set" || op == "start") {
        const int area = int(areas.indexOf(input.value("area").toString()));
        const int first = integer(input, "address", 0);
        if (op == "read") {
            const int count = integer(input, "count", 1);
            if (area < 0 || first < 0 || first > 65535 || count < 1 || count > 2000 || first + count > 65536)
                return failure("请指定寄存器区、零基地址及 1 – 2000 个连续值");
            QJsonArray values;
            for (int i = 0; i < count; ++i) values.append(int(slave.banks[area].value(first + i)));
            return {{"ok", true}, {"area", areas[area]}, {"address", first}, {"values", values}};
        }
        const bool start = op == "start";
        if (start && slave.running()) return failure("请先停止当前从站");
        const auto values = input["values"].toArray();
        const bool edit = input.contains("values") || input.contains("address") || input.contains("area");
        if (edit) {
            if (area < 0 || first < 0 || first > 65535 || values.isEmpty() || values.size() > 2000 ||
                first + values.size() > 65536) return failure("模拟寄存器区、地址或数据长度无效");
            for (auto n : values)
                if (n.toInt(-1) < 0 || n.toInt(-1) > (area < 2 ? 1 : 65535))
                    return failure("模拟寄存器值超出范围");
        }
        if (!start && !edit && !input.contains("delayMs") && !input.contains("dropEvery"))
            return failure("请指定模拟值、延迟或丢弃间隔");
        const int delay = integer(input, "delayMs", start ? 0 : slave.delayMs);
        const int skip = integer(input, "dropEvery", start ? 0 : slave.dropEvery);
        if (delay < 0 || delay > 60000 || skip < 0 || skip > 10000)
            return failure("延迟需为 0 – 60000 ms，丢弃间隔为 0 – 10000");
        if (start) {
            const bool tcp = transport == "tcp";
            const QString bind = input.contains("bind") ? input["bind"].toString() : "127.0.0.1";
            const int port = integer(input, "port", 1502);
            const int id = integer(input, "unit", 1);
            if ((!tcp && transport != "rtu") || id < (tcp ? 0 : 1) || id > (tcp ? 255 : 247) ||
                port < 1 || port > 65535 || (bind != "127.0.0.1" && bind != "0.0.0.0"))
                return failure("请检查从站封装、站号、监听地址与端口");
            slaveLink->setCurrentIndex(tcp ? 0 : 1);
            slaveBind->setCurrentIndex(bind == "0.0.0.0" ? 1 : 0);
            slavePort->setValue(port);
            slaveUnit->setValue(id);
            const auto error = startSlave();
            if (!error.isEmpty()) return failure(error);
        }
        if (edit) {
            auto &bank = slave.banks[area];
            if (bank.isEmpty()) bank.resize(65536);
            for (int i = 0; i < values.size(); ++i) bank[first + i] = quint16(values[i].toInt());
            slaveBank->setCurrentIndex(area);
            slaveFirst->setValue(first);
            renderBank();
        }
        slaveDelay->setValue(delay);
        slaveSkip->setValue(skip);
        if (start) modbusTabs->setCurrentIndex(1);
        return q->modbusStatus();
    }
    if (op != "request" && op != "poll") return failure("未知 Modbus 操作");
    if (!waiting.isEmpty() || pollTimer->isActive() || slave.serial())
        return failure("请先停止主站任务或 RTU 从站");
    const auto state = connection ? connection() : QJsonObject{};
    if (!state["ready"].toBool() || state["replay"].toBool()) return failure("请先连接主站通信通道");
    const int envelope = int(mbModes.indexOf("modbus-" + transport));
    const auto channel = state["type"].toString();
    if (envelope < 0 || (channel != "tcp" && channel != "server" && (channel != "serial" || envelope == TCP)))
        return failure("请选择 Modbus 封装和相符的串口或 TCP 连接");
    const int fc = integer(input, "function", 3), id = integer(input, "unit", 1);
    const int interval = integer(input, "periodMs", 1000), deadlineMs = integer(input, "timeoutMs", 1000);
    const bool read = fc >= 1 && fc <= 4;
    if (id < (envelope == TCP ? 0 : 1) || id > (envelope == TCP ? 255 : 247) ||
        interval < 100 || interval > 60000 || deadlineMs < 100 || deadlineMs > 60000)
        return failure("站号、周期或超时无效");
    if (!read && (op == "poll" || !input["confirm"].toBool() ||
        (fc != 5 && fc != 6 && fc != 15 && fc != 16 && fc != 22 && fc != 23)))
        return failure("轮询仅允许功能码 01 – 04，单次写入需 confirm 为 true");
    const int index = function->findData(fc);
    QStringList args;
    if (input.contains("args")) {
        for (const auto &value : input["args"].toArray())
            args << (value.isString() ? value.toString() : QString::number(value.toInt(-1)));
    } else {
        args << QString::number(integer(input, "address"));
        if (read) args << QString::number(integer(input, "count", 1));
        else if (fc == 5 || fc == 6) args << QString::number(integer(input, "value"));
        else if (fc == 15 || fc == 16) {
            QStringList data;
            for (auto n : input["values"].toArray()) data << QString::number(n.toInt(-1));
            args << QString::number(data.size()) << data.join(' ');
        }
    }
    if (index < 0 || args.size() != functions[index].labels.size()) return failure("功能码参数数量错误");
    // QLineEdit::setText 会截断超过默认长度的文本，不能让已确认的地址或数据在回填后改变。
    for (const auto &arg : args)
        if (arg.size() > 32767) return failure("单个 Modbus 参数超过 32767 个字符");
    try {
        buildPdu(functions[index], args, 0);
    } catch (const QString &reason) {
        return failure(reason);
    }
    updating = true;
    link->setCurrentIndex(envelope);
    unit->setMaximum(envelope == TCP ? 255 : 247);
    unit->setValue(id);
    function->setCurrentIndex(index);
    base->setCurrentIndex(0);
    period->setValue(interval);
    timeout->setValue(deadlineMs);
    for (int i = 0; i < args.size(); ++i) inputs[i]->setText(args[i]);
    updating = false;
    build();
    if (op == "poll") {
        startPoll();
        if (!pollTimer->isActive()) return failure("启动轮询失败");
    } else if (!send(true)) {
        return failure("发送失败");
    }
    modbusTabs->setCurrentIndex(0);
    return q->modbusStatus();
}
