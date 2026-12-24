#include "protocol_p.h"
#include "checksum.h"

#include <QApplication>
#include <QClipboard>

using namespace WaveProtocol;

void ProtocolPanel::Impl::setupCrc() {
    auto layout = page();
    auto first = row(layout);
    for (size_t i = 0; i < wt_crc_count; ++i)
        preset->addItem(QString::fromLatin1(wt_crc_catalog[i].name));
    preset->addItems({"LRC · Modbus ASCII", "自定义 CRC"});
    labeled(first, "算法", preset, 1);
    labeled(first, "位宽", width);
    first->addWidget(refin);
    first->addWidget(refout);
    first->addWidget(crcOrder);
    auto second = row(layout);
    labeled(second, "多项式", poly, 1);
    labeled(second, "初始值", initial, 1);
    labeled(second, "输出异或", xorOut, 1);
    second->addWidget(note("参数均为 HEX"));
    auto third = row(layout);
    labeled(third, "校验输入", crcInputMode);
    third->addStretch();
    auto sampleBtn = action(third, "标准测试向量");
    auto modbusBtn = action(third, "Modbus 样例");
    auto clear = action(third, "清空");
    layout->addWidget(crcInput, 1);
    crcInput->setPlaceholderText("例如 01 03 00 00 00 02");
    crcResult->setObjectName("checksum");
    crcResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    crcResult->setWordWrap(true);
    layout->addWidget(crcResult);
    layout->addWidget(crcOutput, 1);
    auto bottom = row(layout);
    bottom->addWidget(note("完整报文已按所选字节序追加校验值。"));
    bottom->addStretch();
    auto copy = action(bottom, "复制报文");
    auto put = action(bottom, "填入发送区", true);
    connect(copy, &QPushButton::clicked, q, [this] {
        if (!crcMessage.isEmpty())
            QApplication::clipboard()->setText(hex(crcMessage));
    });
    connect(put, &QPushButton::clicked, q, [this] {
        if (!crcMessage.isEmpty())
            emit q->prepareSend(crcMessage);
    });
    connect(clear, &QPushButton::clicked, crcInput, &QPlainTextEdit::clear);
    connect(sampleBtn, &QPushButton::clicked, q, [this] {
        crcInputMode->setCurrentIndex(1);
        crcInput->setPlainText("123456789");
    });
    connect(modbusBtn, &QPushButton::clicked, q, [this] {
        preset->setCurrentIndex(0);
        crcInputMode->setCurrentIndex(0);
        crcInput->setPlainText("01 03 00 00 00 02");
    });
    auto choose = [this] {
        const auto i = size_t(preset->currentIndex());
        const bool custom = i > wt_crc_count;
        const bool lrc = i == wt_crc_count;
        if (!custom) {
            auto spec = wt_crc_catalog[lrc ? 0 : i];
            const int digits = (spec.width + 3) / 4;
            width->setValue(lrc ? 8 : spec.width);
            poly->setText(lrc ? "" : hnum(spec.polynomial, digits));
            initial->setText(lrc ? "" : hnum(spec.initial, digits));
            xorOut->setText(lrc ? "" : hnum(spec.xor_out, digits));
            refin->setChecked(!lrc && spec.reflect_in);
            refout->setChecked(!lrc && spec.reflect_out);
            crcOrder->setCurrentIndex(lrc ? 0 : spec.little_endian);
        } else if (poly->text().isEmpty()) {
            poly->setText("07");
            initial->setText("00");
            xorOut->setText("00");
        }
        width->setEnabled(custom);
        for (auto input : {poly, initial, xorOut})
            input->setReadOnly(!custom);
        refin->setEnabled(custom);
        refout->setEnabled(custom);
        crcOrder->setEnabled(!lrc);
        calculate();
    };
    connect(preset, &QComboBox::currentIndexChanged, q, choose);
    for (auto box : {crcOrder, crcInputMode})
        connect(box, &QComboBox::currentIndexChanged, q, [this] { calculate(); });
    for (auto input : {poly, initial, xorOut})
        connect(input, &QLineEdit::textChanged, q, [this] { calculate(); });
    for (auto toggle : {refin, refout})
        connect(toggle, &QCheckBox::toggled, q, [this] { calculate(); });
    connect(width, &QSpinBox::valueChanged, q, [this] { calculate(); });
    connect(crcInput, &QPlainTextEdit::textChanged, q, [this] { calculate(); });
    crcInput->setPlainText("01 03 00 00 00 02");
    choose();
}

void ProtocolPanel::Impl::calculate() {
    crcMessage.clear();
    crcOutput->clear();
    auto text = crcInput->toPlainText();
    if (text.size() > 262144) {
        crcResult->setText("输入过长，最多 262144 个字符");
        return;
    }
    Bytes input = crcInputMode->currentIndex() ? text.toUtf8() : parseHex(text);
    if (input.isEmpty()) {
        crcResult->setText("请输入待校验数据，HEX 需按完整字节输入。");
        return;
    }
    int bits = width->value();
    quint64 value;
    if (preset->currentIndex() == int(wt_crc_count))
        value = wt_lrc(input.constData(), input.size());
    else {
        bool a, b, c;
        wt_crc_spec spec{};
        spec.width = bits;
        spec.polynomial = poly->text().toULongLong(&a, 16);
        spec.initial = initial->text().toULongLong(&b, 16);
        spec.xor_out = xorOut->text().toULongLong(&c, 16);
        spec.reflect_in = refin->isChecked();
        spec.reflect_out = refout->isChecked();
        if (!a || !b || !c || !spec.polynomial ||
            (bits < 64 && ((spec.polynomial | spec.initial | spec.xor_out) >> bits))) {
            crcResult->setText("检查 HEX 参数与位宽，多项式需非零。");
            return;
        }
        value = wt_crc(input.constData(), input.size(), &spec);
    }
    Bytes suffix = packed(value, (bits + 7) / 8, crcOrder->currentIndex() == 1);
    crcMessage = input + suffix;
    crcResult->setText(QString("0x%1      帧尾  %2      共 %3 字节")
                           .arg(hnum(value, (bits + 3) / 4), hex(suffix))
                           .arg(crcMessage.size()));
    crcOutput->setPlainText(hex(crcMessage));
}
