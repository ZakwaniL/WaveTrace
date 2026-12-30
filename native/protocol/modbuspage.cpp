#include "protocol_p.h"
#include "web/web_dialog.h"

#include <QApplication>
#include <QClipboard>
#include <QJsonArray>
#include <QSignalBlocker>
#include <QtEndian>

using namespace WaveProtocol;

void ProtocolPanel::Impl::setupModbus() {
    page()->addWidget(modbusTabs, 1);
    auto master = new QWidget;
    modbusTabs->addTab(master, "主站调试");
    auto layout = new QVBoxLayout(master);
    setupLab();
    auto first = row(layout);
    for (const auto &op : functions)
        function->addItem((op.code ? hnum(op.code) + " · " : "") + op.title, op.code);
    function->setCurrentIndex(2);
    labeled(first, "封装", link);
    labeled(first, "站号", unit);
    labeled(first, "事务", tid);
    first->addWidget(function, 1);
    first->addWidget(base);
    params->setHorizontalSpacing(8);
    params->setVerticalSpacing(5);
    layout->addLayout(params);
    layout->addWidget(mbHint);
    auto second = row(layout);
    labeled(second, "请求", request, 1);
    request->setReadOnly(true);
    auto copy = action(second, "复制");
    prepare = action(second, "填入发送区");
    once = action(second, "单次请求", true);
    auto third = row(layout);
    labeled(third, "周期 ms", period);
    labeled(third, "超时 ms", timeout);
    poll = action(third, "开始轮询");
    third->addStretch();
    third->addWidget(status, 1);
    status->setWordWrap(true);
    auto fourth = row(layout);
    labeled(fourth, "解析", inspect, 1);
    inspect->setProperty("webTrackFocus", true);
    inspect->setPlaceholderText("输入 RTU / TCP 的 HEX，或以冒号开头的 ASCII 帧");
    fourth->addWidget(direction);
    auto decode = action(fourth, "解析报文");
    labeled(fourth, "浮点序", regOrder);
    layout->addWidget(info, 1);
    info->setMinimumHeight(50);
    layout->addWidget(registers, 3);
    registers->setMinimumHeight(80);
    registers->setEditTriggers(QAbstractItemView::NoEditTriggers);
    auto parse = [this] {
        const int transport = link->currentIndex();
        Bytes data;
        if (transport == ASCII && inspect->text().trimmed().startsWith(':'))
            data = inspect->text().trimmed().toLatin1() + "\r\n";
        else
            data = parseHex(inspect->text());
        const auto m = decodeModbus(data, transport, startAddress, direction->currentIndex());
        showPacket(m);
    };
    connect(decode, &QPushButton::clicked, q, parse);
    connect(inspect, &QLineEdit::returnPressed, q, parse);
    connect(copy, &QPushButton::clicked, q, [this] {
        if (!outgoing.isEmpty())
            QApplication::clipboard()->setText(request->text());
    });
    connect(prepare, &QPushButton::clicked, q, [this] {
        if (!outgoing.isEmpty()) {
            q->stopPolling();
            emit q->prepareSend(outgoing);
        }
    });
    connect(once, &QPushButton::clicked, q, [this] { send(); });
    // 周期发送仅允许功能码 01–04，写入操作必须逐次确认。
    connect(poll, &QPushButton::clicked, q, [this] {
        if (pollTimer->isActive()) {
            q->stopPolling();
            return;
        }
        startPoll();
    });
    connect(function, &QComboBox::currentIndexChanged, q, [this] { resetParams(); });
    for (auto widget : {link, base})
        connect(widget, &QComboBox::currentIndexChanged, q, [this] {
            if (!updating)
                build();
        });
    for (auto widget : {unit, tid, period, timeout})
        connect(widget, &QSpinBox::valueChanged, q, [this] {
            if (!updating)
                build();
        });
    connect(regOrder, &QComboBox::currentIndexChanged, q, [this] { showRegisters(lastValues); });
    deadline->setSingleShot(true);
    deadline->setTimerType(Qt::PreciseTimer);
    pollTimer->setTimerType(Qt::PreciseTimer);
    connect(deadline, &QTimer::timeout, q, [this] {
        // 短 RTU 应答遇到坏 CRC 时，通用分帧器还在等待第八字节以排除请求帧。
        const auto &rest = stream.pending;
        if (waitLink == RTU && rest.size() >= 5 && byte(rest, 0) == waitUnit &&
            byte(rest, 1) == byte(waiting, 0) && byte(rest, 1) >= 1 && byte(rest, 1) <= 4 &&
            rest.size() == byte(rest, 2) + 5 && crc16(rest.chopped(2)) != rest.right(2))
            ++masterRow().crc;
        ++masterRow().timeouts;
        lastResult["state"] = "timeout";
        lastResult["elapsedMs"] = elapsed.nsecsElapsed() / 1e6;
        waiting.clear();
        ++expired;
        stream.pending.clear();
        updateStats("响应超时");
        once->setEnabled(!pollTimer->isActive() && !outgoing.isEmpty());
    });
    connect(pollTimer, &QTimer::timeout, q, [this] {
        if (waiting.isEmpty())
            send();
    });
    resetParams();
    info->setPlainText("请求将发往当前连接。轮询仅适用于 01–04 读取命令。可在上方粘贴报文进行离线解析。");
}

void ProtocolPanel::Impl::resetParams() {
    while (auto item = params->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    inputs.clear();
    const auto &op = functions[function->currentIndex()];
    for (int i = 0; i < op.labels.size(); ++i) {
        auto edit = new QLineEdit(op.defaults[i]);
        edit->setPlaceholderText(op.labels[i]);
        inputs << edit;
        int r = i / 3;
        int c = (i % 3) * 2;
        params->addWidget(note(op.labels[i]), r, c);
        params->addWidget(edit, r, c + 1, 1, i == op.labels.size() - 1 ? 5 - c : 1);
        connect(edit, &QLineEdit::textChanged, q, [this] {
            if (!updating)
                build();
        });
    }
    if (!updating)
        build();
}

void ProtocolPanel::Impl::build() {
    q->stopPolling();
    updating = true;
    const auto &op = functions[function->currentIndex()];
    int fc = op.code;
    int transport = link->currentIndex();
    tid->setEnabled(transport == TCP);
    unit->setMaximum(transport == TCP ? 255 : 247);
    base->setEnabled((fc >= 1 && fc <= 6) || fc == 15 || fc == 16 || fc == 22 || fc == 23 || fc == 24);
    QStringList args;
    for (auto input : inputs)
        args << input->text();
    outgoing.clear();
    pdu.clear();
    lastValues.clear();
    registers->setRowCount(0);
    request->clear();
    startAddress = 0;
    try {
        pdu = buildPdu(op, args, base->currentIndex());
        if (transport != TCP && !unit->value() && fc != 5 && fc != 6 && fc != 15 && fc != 16 && fc != 22 &&
            fc != 21)
            throw QString("串行站号 0 为广播地址，仅可用于写命令");
        if (fc >= 1 && fc <= 4)
            startAddress = word(pdu, 1) + base->currentIndex();
        if (fc == 23)
            startAddress = word(pdu, 1) + base->currentIndex();
        outgoing = wrap(pdu, transport, unit->value(), tid->value());
        request->setText(transport == ASCII ? QString::fromLatin1(outgoing.trimmed()) : hex(outgoing));
        request->setCursorPosition(0);
        mbHint->setObjectName("secondary");
        QString hint = "数值支持十进制或 0x 前缀。多个值用空格分隔。";
        if (fc == 20 || fc == 21)
            hint = "每组记录用英文分号分隔，组内各值用逗号或空格分隔。";
        if (fc == 43)
            hint = "MEI 0x0E 使用识别码 1–4 和对象 ID，其他类型使用 HEX 数据。";
        if (!unit->value() && transport != TCP)
            hint = "广播写入将影响总线上全部从站，不会收到响应。";
        mbHint->setText(QString("%1 字节   ·   %2").arg(outgoing.size()).arg(hint));
    } catch (const QString &reason) {
        const bool unfilled = args == op.defaults && args.contains(QString());
        mbHint->setObjectName(unfilled ? "secondary" : "warning");
        mbHint->setText(unfilled ? "请填写请求参数，或在下方粘贴报文解析。" : reason);
    }
    // 读响应不含起始地址。同一封装下切换寄存器也要给录制器留下一份新快照。
    const bool changed = stream.mbAddress != startAddress;
    stream.mbAddress = startAddress;
    bool allow = !outgoing.isEmpty();
    once->setEnabled(allow);
    prepare->setEnabled(allow);
    poll->setEnabled(allow && fc >= 1 && fc <= 4);
    once->setText(fc >= 1 && fc <= 4 ? "单次读取" : "单次请求");
    updating = false;
    if (changed && !loading && mbModes.contains(stream.mode))
        emit q->modbusAddressChanged();
}

void ProtocolPanel::Impl::startPoll() {
    int fc = function->currentData().toInt();
    if (fc < 1 || fc > 4 || outgoing.isEmpty() || !waiting.isEmpty() ||
        (link->currentIndex() != TCP && !unit->value())) return;
    q->setMode(mbModes[link->currentIndex()]);
    sent = good = bad = expired = 0;
    masterStats[link->currentIndex() * 256 + unit->value()].previous.invalidate();
    pollTimer->start(period->value());
    poll->setText("停止轮询");
    once->setEnabled(false);
    if (!send()) q->stopPolling();
}

bool ProtocolPanel::Impl::send(bool confirmed) {
    if (outgoing.isEmpty() || !waiting.isEmpty())
        return false;
    if (slave.serial()) {
        status->setText("请先停止 RTU 从站");
        return false;
    }
    int fc = function->currentData().toInt();
    int transport = link->currentIndex();
    if (!confirmed && (fc == 0 || fc == 5 || fc == 6 || fc == 8 || fc == 15 || fc == 16 || fc == 21 || fc == 22 ||
        fc == 23 || fc == 43)) {
        QStringList details;
        const auto &op = functions[function->currentIndex()];
        for (int i = 0; i < inputs.size(); ++i)
            details << op.labels[i] + "  " + inputs[i]->text();
        QString warning = (transport != TCP && !unit->value()) ? "广播将写入总线上的全部从站。"
                                                               : "此命令可能改变设备状态。";
        const auto command = outgoing;
        const auto summary = QString("%1\n当前连接 · %2 · 站号 %3 · %4\n%5\n\n%6")
                                 .arg(warning, link->currentText())
                                 .arg(unit->value())
                                 .arg(function->currentText(), details.join("\n"), request->text());
        if (WebDialog::warning(q, "确认发送 Modbus 命令", summary, WebDialog::Yes | WebDialog::Cancel,
                               WebDialog::Cancel) != WebDialog::Yes ||
            outgoing != command || !waiting.isEmpty() || slave.serial())
            return false;
    }
    q->setMode(mbModes[transport]);
    stream.mbAddress = startAddress;
    stream.pending.clear();
    waitUnit = unit->value();
    waitTid = tid->value();
    waitLink = transport;
    waitLine = transport == RTU ? serialLine() : ModbusLine{};
    waitBytes = int(outgoing.size());
    bool broadcast = transport != TCP && waitUnit == 0;
    if (!broadcast) {
        waiting = pdu;
        once->setEnabled(false);
        elapsed.start();
        deadline->start(timeout->value());
    }
    Bytes bytes = outgoing;
    lastResult = {{"unit",waitUnit}, {"function",fc}, {"transaction",transport == TCP ? waitTid : -1},
                  {"state",broadcast ? "broadcast" : "pending"}};
    if (!slave.serialWrite || !slave.serialWrite(bytes)) {
        q->stopPolling();
        lastResult["state"] = "failed";
        updateStats("发送失败");
        return false;
    }
    ++sent;
    masterRow().request();
    updateStats(broadcast ? "广播 · 无应答" : "等待响应");
    if (transport == TCP) {
        QSignalBlocker block(tid);
        tid->setValue((waitTid + 1) & 0xffff);
        outgoing = wrap(pdu, TCP, waitUnit, tid->value());
        request->setText(hex(outgoing));
    }
    return true;
}

void ProtocolPanel::Impl::updateStats(const QString &message) {
    status->setText(QString("%1   ·   请求 %2   成功 %3   异常 %4   超时 %5")
                        .arg(message)
                        .arg(sent)
                        .arg(good)
                        .arg(bad)
                        .arg(expired));
}

// 仅匹配当前请求的响应可以停止超时计时器并更新成功统计。
void ProtocolPanel::Impl::accept(DecodedFrame &item) {
    int transport = int(mbModes.indexOf(stream.mode));
    if (transport < 0 || item.raw.isEmpty())
        return;
    // 非当前请求的回复保留原始记录，不能按正在轮询的地址发布到波形、共享数据或自动化。
    if (waiting.isEmpty() && pollTimer->isActive()) {
        item.values.clear();
        return;
    }
    if (waiting.isEmpty() && !q->property("webActive").toBool())
        return;
    if (!item.error.isEmpty() && !item.error.startsWith("异常 0x")) {
        if (!waiting.isEmpty() && transport == RTU && waitLink == RTU &&
            byte(item.raw, 0) == waitUnit && item.error.startsWith("CRC16"))
            ++masterRow().crc;
        info->setPlainText(item.error);
        showRegisters({});
        return;
    }
    auto m = decodeModbus(item.raw, transport, stream.mbAddress, waiting.isEmpty() ? 0 : 2);
    if (!waiting.isEmpty()) {
        if (transport != waitLink || waitUnit != m.unit || (transport == TCP && m.transaction != waitTid) ||
            (m.code & 127) != byte(waiting, 0)) {
            item.values.clear();
            return;
        }
        if (!m.exception) {
            if (!m.frame.error.isEmpty() || !m.response)
                return;
            if ((m.code >= 1 && m.code <= 4) || m.code == 0x17) {
                // 自定义 PDU 也可能使用标准功能码，但未必包含完整的数量字段。
                if (waiting.size() < 5) {
                    item.values.clear();
                    return;
                }
                int qty = word(waiting, 3);
                if (m.registers.size() != (m.code > 2 ? qty : ((qty + 7) / 8) * 8)) {
                    item.values.clear();
                    item.error = "响应数量与请求不匹配";
                    info->setPlainText(item.error);
                    showRegisters({});
                    return;
                }
                m.registers.resize(qty);
                if (m.code <= 2 && qty < 32)
                    for (int i = qty; i < 32; ++i)
                        item.values.remove(QString("B%1").arg(startAddress + i));
            }
            if ((m.code == 5 || m.code == 6 || m.code == 22 || m.code == 21) && m.pdu != waiting)
                return;
            if ((m.code == 15 || m.code == 16) && m.pdu != waiting.left(5))
                return;
            ++good;
        } else
            ++bad;
        const auto ms = elapsed.nsecsElapsed() / 1e6;
        masterRow().reply(ms, m.exception, waitLine.cycleMs(waitBytes + int(item.raw.size())));
        QJsonArray values;
        for (int value : m.registers) values.append(value);
        lastResult["state"] = m.exception ? "exception" : "ok";
        lastResult["elapsedMs"] = ms;
        lastResult["values"] = values;
        lastResult["error"] = m.frame.error;
        lastResult["hex"] = hex(item.raw);
        deadline->stop();
        waiting.clear();
        once->setEnabled(!pollTimer->isActive() && !outgoing.isEmpty());
        updateStats(QString("%1 ms").arg(elapsed.elapsed()));
    }
    showPacket(m);
}

void ProtocolPanel::Impl::showPacket(const ModbusPacket &m) {
    info->setPlainText(m.frame.description + (m.frame.error.isEmpty() ? QString() : "\n" + m.frame.error));
    // 无数据或校验失败时同步清空旧值，避免将上一帧读数误认为当前结果。
    showRegisters(m.registers);
    // 收到新报文时保留用户正在手工输入的样例。
    if (!inspect->hasFocus() && !inspect->property("webFocus").toBool()) {
        const bool ascii = link->currentIndex() == ASCII && m.frame.raw.startsWith(':');
        inspect->setText(ascii ? QString::fromLatin1(m.frame.raw.trimmed()) : hex(m.frame.raw));
    }
}

void ProtocolPanel::Impl::showRegisters(const QVector<int> &values) {
    registers->setUpdatesEnabled(false);
    registers->setRowCount(int(values.size()));
    for (int i = 0; i < values.size(); ++i) {
        int val = values[i];
        cell(registers, i, 0, QString::number(startAddress + i));
        cell(registers, i, 1, hnum(val, 4));
        cell(registers, i, 2, QString::number(val));
        cell(registers, i, 3, QString::number(val >= 32768 ? val - 65536 : val));
        QString field = "—";
        if (!(i % 2) && i + 1 < values.size()) {
            Bytes pair = packed(val, 2) + packed(values[i + 1], 2);
            Bytes reordered;
            for (int j = 0; j < 4; ++j)
                reordered += pair.at(j ^ regOrder->currentIndex());
            float x = qFromBigEndian<float>(reordered.constData());
            field = QString::number(x, 'g', 8);
        }
        cell(registers, i, 4, field);
        int delta = i < lastValues.size() ? val - lastValues[i] : 0;
        cell(registers, i, 5, delta ? (delta > 0 ? "+" : "") + QString::number(delta) : "—");
        registers->item(i, 5)->setForeground(QColor(delta > 0   ? "#008056"
                                                    : delta < 0 ? "#c34322"
                                                                : "#7890a9"));
    }
    registers->setUpdatesEnabled(true);
    lastValues = values;
}
