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
    auto tpl = new QHBoxLayout(templatePane);
    tpl->setContentsMargins(0, 0, 0, 0);
    tpl->addWidget(note("解析模板"));
    tpl->addWidget(pattern);
    auto suggest = action(tpl, "从指令提取");
    layout->addWidget(templatePane);
    connect(suggest, &QPushButton::clicked, q, [this] {
        const auto s = (sampleType->currentIndex() ? sample->text() : QString::fromUtf8(parseHex(sample->text()))).trimmed();
        if (s.isEmpty() || s.contains('\n') || s.contains(QChar::ReplacementCharacter)) {
            preview->setPlainText("请先输入一条完整的文本指令，或从收发记录打开协议预览。");
            return;
        }
        // 数值后允许紧接单位，保留单位原文。跳过通道名内的数字和 0x 前缀的十六进制值。
        static const Regex token("(?<![\\p{L}0-9_.])(?![-+]?0[xX][0-9A-Fa-f])(" + numberPattern +
                                 ")(?![0-9_.])");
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
            if (names.size() == 32) {
                preview->setPlainText("最多可提取 32 个字段，请缩短指令或手动设置模板。");
                return;
            }
            for (int n = 2; names.contains(name); ++n) {
                const auto suffix = QString("_%1").arg(n);
                name = l.captured(1).left(32 - suffix.size()) + suffix;
            }
            result += prefix + "{" + name + "}";
            names << name;
            at = int(m.capturedEnd());
        }
        if (!names.isEmpty())
            pattern->setText(result + s.mid(at));
        else
            preview->setPlainText("指令中没有可提取的数值。");
    });
    auto options = new QVBoxLayout(binaryPane);
    options->setContentsMargins(0, 0, 0, 0);
    options->setSpacing(6);
    auto first = row(options);
    labeled(first, "帧头", sync, 1);
    sync->setPlaceholderText("HEX，可留空");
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
    auto infer = action(second, "按指令分字节");
    fields->setMinimumHeight(100);
    fields->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
    fields->setColumnWidth(0, 135);
    fields->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    fields->setColumnWidth(2, 88);
    options->addWidget(fields, 1);
    options->addWidget(fieldHint);
    layout->addWidget(binaryPane, 3);
    auto test = row(layout);
    labeled(test, "收到的指令", sampleType);
    sample->setPlaceholderText("粘贴一条接收指令，或从收发记录打开协议预览");
    sample->setMaxLength(5 * 8192);
    sample->setProperty("webTrackFocus", true);
    test->addWidget(sample, 1);
    auto prepareTest = action(test, "填入发送区");
    layout->addWidget(preview, 2);
    preview->setMinimumHeight(56);
    connect(infer, &QPushButton::clicked, q, [this] {
        const auto raw = sampleType->currentIndex() ? sample->text().toUtf8() : parseHex(sample->text());
        if (raw.isEmpty() || raw.size() > 8192) {
            preview->setPlainText("请先输入一条有效指令，最长 8192 字节。");
            return;
        }
        // 单帧只能确定字节数和每个字节的值，语义、校验和字节序由用户指定。
        loading = true;
        sync->clear();
        lengthType->setCurrentIndex(0);
        fixed->setValue(int(raw.size()));
        check->setCurrentIndex(0);
        fields->setRowCount(0);
        for (int i = 0; i < qMin(32, int(raw.size())); ++i)
            addField({QString("B%1").arg(i), QString::number(i), "u8", "1", "0", ""});
        loading = false;
        compile();
        fieldHint->setText(QString("按 %1 字节定长解析，已列出前 %2 字节。请按设备协议调整字段类型、倍率和校验。")
                               .arg(raw.size()).arg(fields->rowCount()));
    });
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
        auto prefix = sample->text().left(at);
        prefix.remove("0x", Qt::CaseInsensitive).remove(Regex("[^0-9A-Fa-f]"));
        const int offset = int(prefix.size()) / 2;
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
                         "RTU 按功能码和 CRC 分帧。发送与轮询请使用 Modbus 工具。",
                         "ASCII 以冒号起始，以 CRLF 结束。校验使用 LRC。",
                         "TCP 按 MBAP 长度分帧。发送与轮询请使用 Modbus 工具。"};
    helper->setText(hints.value(index));
    binaryPane->setVisible(index == 4);
    templatePane->setVisible(index == 2);
    loading = true;
    // 切换解析方式时保留用户粘贴或从收发记录选取的原始指令。
    if (sample->text().isEmpty())
        sampleType->setCurrentIndex(index < 3 ? 1 : 0);
    const int transport = int(mbModes.indexOf(q->mode()));
    if (transport >= 0 && link->currentIndex() != transport)
        link->setCurrentIndex(transport);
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
        stream.invalid = "请从指令提取数值，或填写 1–32 个名称唯一的占位符";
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
        if ((!sync->text().trimmed().isEmpty() && fmt.sync.isEmpty()) || fmt.sync.size() > 32 ||
            (fmt.lengthWidth && fmt.sync.isEmpty()))
            stream.invalid = "帧头应为 1–32 个 HEX 字节，定长帧可留空";
        if (fmt.lengthWidth && fmt.lengthAt + fmt.lengthWidth > 8192)
            stream.invalid = "长度字段超出 8192 字节边界";
        if (!fields->rowCount())
            stream.invalid = "请点击“按指令分字节”或手动添加字段。";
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
    // 预览使用独立副本，不消费串口尚未收齐的半帧。
    Stream test = stream;
    test.pending.clear();
    QStringList text;
    Frames result;
    bool recognizedModbus = false;
    if (sampleBytes.isEmpty()) {
        text << (s.trimmed().isEmpty() ? "输入一条收到的指令即可预览解析结果。" : "请检查 HEX 字节格式和长度。");
    } else if (sampleBytes.size() > 8192) {
        text << "指令超过 8192 字节，请仅输入一帧。";
        sampleBytes.clear();
    } else if (stream.mode == "auto" && !sampleType->currentIndex()) {
        // 尝试完整的标准帧。无法确定协议时只展示字节，不猜测物理量和单位。
        for (int transport : {RTU, ASCII, TCP}) {
            const auto frame = decodeModbus(sampleBytes, transport).frame;
            if (frame.error.isEmpty() && !frame.description.isEmpty()) {
                text << QString("识别为 %1，连续接收请选用对应的协议。").arg(mbModes.at(transport));
                recognizedModbus = true;
                result << frame;
                break;
            }
        }
        if (result.isEmpty()) {
            const auto decoded = QString::fromUtf8(sampleBytes);
            const bool printable = decoded.toUtf8() == sampleBytes &&
                !decoded.contains(Regex("[\\x00-\\x08\\x0b\\x0c\\x0e-\\x1f\\x7f]"));
            if (printable || sampleBytes.endsWith(Bytes::fromHex("0000807f"))) {
                result = test.feed(sampleBytes, true);
            } else {
                text << QString("收到 %1 字节。选择自定义二进制后可按指令分字节。").arg(sampleBytes.size());
                for (int i = 0; i < qMin(32, int(sampleBytes.size())); ++i)
                    text << QString("B%1    0x%2    %3").arg(i).arg(hnum(byte(sampleBytes, i))).arg(byte(sampleBytes, i));
                if (sampleBytes.size() > 32)
                    text << "仅预览前 32 字节。";
            }
        }
    } else {
        result = test.feed(sampleBytes, true);
    }
    for (const auto &f : result) {
        if (!f.error.isEmpty())
            text << f.error;
        else {
            text << f.description;
            if (stream.mode != "binary" && !stream.mode.startsWith("modbus")) {
                for (auto it = f.values.begin(); it != f.values.end(); ++it)
                    text << QString("%1    %2").arg(it.key(), QString::number(it.value(), 'g', 10));
                if (f.values.isEmpty() && !recognizedModbus)
                    text << "未提取到数值字段。";
            }
        }
        if (text.size() > 96) {
            text << "仅预览前 96 行";
            break;
        }
    }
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
