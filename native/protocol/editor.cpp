#include "protocol_p.h"

#include <QHeaderView>
#include <QSignalBlocker>
#include <cmath>

using namespace WaveProtocol;

void ProtocolPanel::Impl::setupEditor() {
    auto layout = page();
    auto top = row(layout);
    labeled(top, "接收协议", selection);
    top->addWidget(helper, 1);
    helper->setWordWrap(true);
    helper->setMinimumWidth(80);
    auto example = action(top, "载入样例");
    auto tpl = new QHBoxLayout(templatePane);
    tpl->setContentsMargins(0, 0, 0, 0);
    tpl->addWidget(note("解析模板"));
    tpl->addWidget(pattern);
    auto suggest = action(tpl, "从样例提取");
    layout->addWidget(templatePane);
    connect(suggest, &QPushButton::clicked, q, [this] {
        auto s = sampleType->currentIndex() ? sample->text() : QString::fromUtf8(parseHex(sample->text()));
        static const Regex token("(?<![\\p{L}0-9_.])(" + numberPattern + ")(?![\\p{L}0-9_.])");
        static const Regex label("(" + namePattern + ")\\s*[:=]\\s*$");
        auto it = token.globalMatch(s);
        QString result;
        int at = 0;
        QStringList names;
        while (it.hasNext()) {
            auto m = it.next();
            QString prefix = s.mid(at, m.capturedStart() - at);
            auto l = label.match(prefix);
            QString name = l.hasMatch() ? l.captured(1) : QString("CH%1").arg(names.size() + 1);
            while (names.contains(name))
                name += '_';
            result += prefix + "{" + name + "}";
            names << name;
            at = int(m.capturedEnd());
        }
        if (!names.isEmpty())
            pattern->setText(result + s.mid(at));
        else
            preview->setPlainText("样例中没有可提取的数值。");
    });
    auto options = new QVBoxLayout(binaryPane);
    options->setContentsMargins(0, 0, 0, 0);
    options->setSpacing(6);
    auto first = row(options);
    labeled(first, "帧头", sync, 1);
    sync->setPlaceholderText("HEX");
    first->addWidget(order);
    first->addWidget(lengthType);
    labeled(first, "帧长", fixed);
    labeled(first, "长度位", lengthAt);
    labeled(first, "加数", extra);
    auto second = row(options);
    labeled(second, "帧尾校验", check);
    labeled(second, "校验起点", checkAt);
    second->addStretch();
    auto add = action(second, "＋ 字段");
    auto del = action(second, "删除行");
    auto reset = action(second, "电源板模板");
    fields->setMinimumHeight(100);
    fields->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    fields->setColumnWidth(0, 135);
    fields->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    fields->setColumnWidth(2, 88);
    options->addWidget(fields, 1);
    options->addWidget(fieldHint);
    layout->addWidget(binaryPane, 3);
    auto test = row(layout);
    labeled(test, "离线样例", sampleType);
    sample->setProperty("webTrackFocus", true);
    test->addWidget(sample, 1);
    auto prepareTest = action(test, "填入发送区");
    layout->addWidget(preview, 2);
    preview->setMinimumHeight(56);
    auto populate = [this] {
        loading = true;
        sync->setText("AA 55");
        order->setCurrentIndex(0);
        fixed->setValue(9);
        lengthAt->setValue(2);
        lengthType->setCurrentIndex(1);
        extra->setValue(5);
        check->setCurrentIndex(1);
        checkAt->setValue(0);
        fields->setRowCount(0);
        for (auto &f : BinaryFormat().fields)
            addField({f.name, QString::number(f.start), f.type, QString::number(f.scale), "0", f.unit});
        sampleType->setCurrentIndex(0);
        sample->setText(hex(powerFrame));
        loading = false;
    };
    populate();
    connect(add, &QPushButton::clicked, q, [this] {
        if (fields->rowCount() >= 32) {
            fieldHint->setText("最多可添加 32 个字段");
            return;
        }
        addField({QString("CH%1").arg(fields->rowCount() + 1), "0", "u8", "1", "0", ""});
        fields->selectRow(fields->rowCount() - 1);
        compile();
    });
    connect(del, &QPushButton::clicked, q, [this] {
        if (fields->currentRow() < 0)
            return;
        fields->removeRow(fields->currentRow());
        compile();
    });
    connect(reset, &QPushButton::clicked, q, [this, populate] {
        populate();
        compile();
    });
    connect(example, &QPushButton::clicked, q, [this] { chooseMode(false); });
    connect(sample, &QLineEdit::textChanged, q, [this] { showSample(); });
    connect(sampleType, &QComboBox::currentIndexChanged, q, [this] { showSample(); });
    connect(prepareTest, &QPushButton::clicked, q, [this] {
        if (!sampleBytes.isEmpty())
            emit q->prepareSend(sampleBytes);
    });
    connect(selection, &QComboBox::currentIndexChanged, q, [this] {
        if (!loading)
            chooseMode();
    });
    connect(fields, &QTableWidget::itemChanged, q, [this] { compile(); });
    connect(fields, &QTableWidget::currentCellChanged, q, [this](int i) { showField(i); });
    connect(sample, &QLineEdit::cursorPositionChanged, q, [this](int, int at) {
        if (loading || q->mode() != "binary" || sampleType->currentIndex() != 0 ||
            (!sample->hasFocus() && !sample->property("webFocus").toBool()))
            return;
        int offset = int(sample->text().left(at).remove(Regex("[^0-9A-Fa-f]")).size()) / 2;
        const auto &list = stream.binary.fields;
        for (int i = 0; i < list.size(); ++i) {
            if (offset >= list[i].start && offset < list[i].start + list[i].bytes()) {
                QSignalBlocker block(fields);
                fields->selectRow(i);
                break;
            }
        }
    });
    for (auto box : {order, lengthType, check})
        connect(box, &QComboBox::currentIndexChanged, q, [this] { compile(); });
    for (auto box : {lengthAt, fixed, extra, checkAt})
        connect(box, &QSpinBox::valueChanged, q, [this] { compile(); });
    for (auto text : {pattern, sync})
        connect(text, &QLineEdit::textChanged, q, [this] { compile(); });
}

void ProtocolPanel::Impl::addField(const QStringList &values) {
    QSignalBlocker block(fields);
    int i = fields->rowCount();
    fields->insertRow(i);
    auto type = combo(types);
    type->setCurrentText(values.value(2));
    fields->setCellWidget(i, 2, type);
    connect(type, &QComboBox::currentIndexChanged, q, [this] { compile(); });
    for (int j : {0, 1, 3, 4, 5})
        cell(fields, i, j, values.value(j), true);
}

void ProtocolPanel::Impl::chooseMode(bool notify) {
    if (notify)
        q->stopPolling();
    int index = selection->currentIndex();
    QStringList hints = {"自动识别文本、CSV、JSON 和 JustFloat。纯二进制建议指定协议。",
                         "每行一帧。支持键值对、CSV、JSON 对象和数值数组。",
                         "用 {名称} 匹配数值。其他字符按原样匹配，空格可变。",
                         "每帧 1–8 个小端 float32，帧尾 00 00 80 7F。",
                         "从 0 计数。变长帧的总长等于长度字段值加上加数。",
                         "AA 55 · 4 字节载荷 · CRC16 MODBUS。自定义二进制可编辑同款模板。",
                         "RTU 按功能码和 CRC 分帧。发送与轮询请使用 Modbus 工具。",
                         "ASCII 以冒号起始，以 CRLF 结束。校验使用 LRC。",
                         "TCP 按 MBAP 长度分帧。发送与轮询请使用 Modbus 工具。"};
    helper->setText(hints.value(index));
    binaryPane->setVisible(index == 4);
    templatePane->setVisible(index == 2);
    loading = true;
    sampleType->setCurrentIndex(index < 3 ? 1 : 0);
    if (index < 3)
        sample->setText(index == 2 ? "A:15 B:16" : "Temperature=23.65,Humidity=42.1,Pressure=100.2");
    else if (index == 3)
        sample->setText("00 00 80 3F 00 00 20 40 00 00 80 7F");
    else if (index < 6)
        sample->setText(hex(powerFrame));
    else {
        if (link->currentIndex() != index - 6)
            link->setCurrentIndex(index - 6);
        sample->setText(hex(wrap(Bytes::fromHex("0304000afff6"), index - 6, 1, 1)));
    }
    loading = false;
    compile(notify);
}

void ProtocolPanel::Impl::compile(bool notify) {
    if (loading)
        return;
    lengthAt->setEnabled(lengthType->currentIndex() != 0);
    extra->setEnabled(lengthType->currentIndex() != 0);
    fixed->setEnabled(lengthType->currentIndex() == 0);
    checkAt->setEnabled(check->currentIndex() != 0);
    stream.pending.clear();
    stream.invalid.clear();
    stream.mode = q->mode();
    stream.binary = BinaryFormat();
    if (stream.mode == "template" && !stream.tmpl.compile(pattern->text().trimmed()))
        stream.invalid = "请使用 1–32 个名称唯一的占位符，如 A:{A} B:{B}";
    if (stream.mode == "binary") {
        auto &fmt = stream.binary;
        fmt.sync = parseHex(sync->text());
        fmt.little = order->currentIndex() == 0;
        fmt.lengthWidth = lengthType->currentIndex();
        fmt.fixed = fixed->value();
        fmt.lengthAt = lengthAt->value();
        fmt.extra = extra->value();
        fmt.check = check->currentIndex();
        fmt.checkFrom = checkAt->value();
        fmt.fields.clear();
        if (fmt.sync.isEmpty() || fmt.sync.size() > 32)
            stream.invalid = "帧头应为 1–32 个 HEX 字节";
        if (fmt.lengthWidth && fmt.lengthAt + fmt.lengthWidth > 8192)
            stream.invalid = "长度字段超出 8192 字节边界";
        if (!fields->rowCount())
            stream.invalid = "请先添加字段";
        QStringList names;
        for (int i = 0; i < fields->rowCount(); ++i) {
            auto get = [&](int col) { return fields->item(i, col)->text().trimmed(); };
            Field field;
            field.name = get(0);
            bool offsetOk, scaleOk, biasOk;
            field.start = get(1).toInt(&offsetOk);
            field.type = static_cast<QComboBox *>(fields->cellWidget(i, 2))->currentText();
            field.scale = get(3).toDouble(&scaleOk);
            field.bias = get(4).toDouble(&biasOk);
            field.unit = get(5);
            if (field.name.isEmpty() || names.contains(field.name) || !offsetOk || field.start < 0 ||
                field.start > 8191 || !scaleOk || !biasOk || !std::isfinite(field.scale) ||
                !std::isfinite(field.bias)) {
                stream.invalid = QString("请检查第 %1 行的字段名、起点、倍率与偏移量").arg(i + 1);
                break;
            }
            names << field.name;
            fmt.fields << field;
        }
    }
    showSample();
    if (notify)
        emit q->modeChanged(stream.mode);
}

void ProtocolPanel::Impl::showSample() {
    if (loading)
        return;
    const QString s = sample->text();
    sampleBytes = sampleType->currentIndex() ? s.toUtf8() : parseHex(s);
    if (!sampleBytes.isEmpty() && sampleType->currentIndex() &&
        (stream.mode == "auto" || stream.mode == "template" || stream.mode == "text"))
        sampleBytes += '\n';
    // 预览使用独立副本，不消费串口尚未收齐的半帧。
    Stream test = stream;
    test.pending.clear();
    auto result = test.feed(sampleBytes);
    QStringList text;
    if (sampleBytes.isEmpty())
        text << "请输入完整的样例数据。";
    for (const auto &f : result) {
        if (!f.error.isEmpty())
            text << f.error;
        else {
            text << f.description;
            if (stream.mode == "power")
                text << QString("偏移 3   序号 %1\n偏移 4–5   %2   小端 u16 × 0.001 V\n偏移 6   bit0 = %3   "
                                "欠压标志")
                            .arg(byte(f.raw, 3))
                            .arg(hex(f.raw.mid(4, 2)))
                            .arg(byte(f.raw, 6) & 1);
            if (stream.mode != "binary" && stream.mode != "power" && !stream.mode.startsWith("modbus")) {
                for (auto it = f.values.begin(); it != f.values.end(); ++it)
                    text << QString("%1    %2").arg(it.key(), QString::number(it.value(), 'g', 10));
                if (f.values.isEmpty())
                    text << "未提取到数值字段。";
            }
        }
        if (text.size() > 96) {
            text << "仅预览前 96 行";
            break;
        }
    }
    if (!test.pending.isEmpty())
        text << QString("帧尚未完整 · 等待后续字节（已缓冲 %1 字节）").arg(test.pending.size());
    if (stream.mode == "binary") {
        QSignalBlocker block(fields);
        DecodedFrame f = result.value(0);
        for (int i = 0; i < fields->rowCount(); ++i) {
            auto item = stream.binary.fields.value(i);
            bool valid = f.values.contains(item.name);
            cell(fields, i, 6, !item.name.isEmpty() ? hex(f.raw.mid(item.start, item.bytes())) : "");
            cell(fields, i, 7, valid ? QString::number(f.values.value(item.name), 'g', 9) : "—");
        }
        fieldHint->setText("双击编辑字段，单击行定位字节。解析值 = 原始值 × 倍率 + 偏移量");
    }
    preview->setPlainText(text.join('\n'));
}

void ProtocolPanel::Impl::showField(int index) {
    if (loading || index < 0 || index >= stream.binary.fields.size() || sampleType->currentIndex())
        return;
    Field f = stream.binary.fields[index];
    if (sampleBytes.size() < f.start + f.bytes())
        return;
    QSignalBlocker block(sample);
    sample->setText(hex(sampleBytes));
    sample->setSelection(f.start * 3, f.bytes() * 3 - 1);
    fieldHint->setText(QString("%1   ·   偏移 %2   ·   %3 字节   ·   %4")
                           .arg(f.name)
                           .arg(f.start)
                           .arg(f.bytes())
                           .arg(hex(sampleBytes.mid(f.start, f.bytes()))));
}
