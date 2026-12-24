#include "firmware_p.h"
#include <QApplication>
#include <QClipboard>
#include "web/web_dialog.h"
#include <QtEndian>
#include <cstring>

namespace wt::tools_private {

// 先检验原始记录的校验和与地址，再合并数据段。错误不会覆盖原有固件。
QByteArray hexRecord(quint8 type, quint16 address, const QByteArray &data) {
    QByteArray b;
    b += char(data.size());
    b += char(address >> 8);
    b += char(address);
    b += char(type);
    b += data;
    quint8 sum = 0;
    for (char c : b)
        sum += quint8(c);
    b += char(-sum);
    return ":" + b.toHex().toUpper() + "\r\n";
}
bool parseHex(const QByteArray &text, Firmware &firmware, QString &why) {
    quint64 base = 0;
    bool eof = false;
    Firmware out;
    int line = 0;
    qsizetype off = 0;
    while (off < text.size()) {
        qsizetype next = text.indexOf('\n', off);
        if (next < 0)
            next = text.size();
        auto s = text.mid(off, next - off).trimmed();
        off = next + 1;
        ++line;
        if (s.isEmpty())
            continue;
        auto bad = [&](QString detail) {
            why = QString("第 %1 行 · %2").arg(line).arg(detail);
            return false;
        };
        if (eof || !s.startsWith(':') || s.size() < 11 || s.size() > 521)
            return bad("记录格式错误或位于文件结束标记之后。");
        for (int k = 1; k < s.size(); ++k) {
            char c = s.at(k);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
                return bad("非十六进制字符。");
        }
        QByteArray b = QByteArray::fromHex(s.mid(1));
        if (2 * b.size() + 1 != s.size() || b.size() < 5 || quint8(b[0]) + 5 != b.size())
            return bad("数据长度错误。");
        quint8 total = 0;
        for (auto c : b)
            total += quint8(c);
        if (total)
            return bad("校验和错误。");
        const auto type = quint8(b[3]);
        quint16 address = qFromBigEndian<quint16>(b.constData() + 1);
        if (type && address)
            return bad("控制记录地址必须为 0000。");
        auto payload = b.mid(4, quint8(b[0]));
        if (!type) {
            if (!out.insert(base + address, payload, why))
                return bad(why);
        } else if (type == 1 && payload.isEmpty())
            eof = true;
        else if ((type == 2 || type == 4) && payload.size() == 2)
            base = quint64(qFromBigEndian<quint16>(payload.constData())) << (type == 2 ? 4 : 16);
        else if ((type == 3 || type == 5) && payload.size() == 4 && out.start.isEmpty())
            out.start = hexRecord(type, 0, payload);
        else
            return bad("记录类型、入口或长度无效。");
    }
    if (!eof || out.segments.isEmpty()) {
        why = "缺少 HEX 结束记录或有效数据。";
        return false;
    }
    firmware = out;
    return true;
}
QByteArray asIntelHex(const Firmware &firmware) {
    QByteArray out;
    quint32 base = 0;
    for (auto it = firmware.segments.cbegin(); it != firmware.segments.cend(); ++it) {
        quint32 addr = it.key();
        for (qsizetype pos = 0; pos < it.value().size();) {
            if ((addr >> 16) != base) {
                base = addr >> 16;
                QByteArray header;
                header += char(base >> 8);
                header += char(base);
                out += hexRecord(4, 0, header);
            }
            int n = qMin(16, int(0x10000 - (addr & 65535)));
            auto bytes = it.value().mid(pos, n);
            out += hexRecord(0, quint16(addr), bytes);
            pos += bytes.size();
            addr += quint32(bytes.size());
        }
    }
    return out + firmware.start + hexRecord(1, 0, {});
}
bool loadFirmware(const QString &name, QString base, Firmware &out, QString &why) {
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly)) {
        why = file.errorString();
        return false;
    }
    if (file.size() <= 0 || file.size() > 64 * 1024 * 1024) {
        why = "请使用大小在 1 B 到 64 MiB 的文件。";
        return false;
    }
    QByteArray raw = file.readAll();
    if (raw.size() != file.size()) {
        why = "读取不完整。";
        return false;
    }
    QString ext = QFileInfo(name).suffix().toLower();
    if (ext == "hex" || ext == "ihx")
        return parseHex(raw, out, why);
    if (ext != "bin") {
        why = "需要 Intel HEX 或 BIN 文件。";
        return false;
    }
    bool ok;
    quint32 address = base.trimmed().toUInt(&ok, 16);
    if (!ok) {
        why = "请输入 BIN 起始地址，例如 08000000。";
        return false;
    }
    out = {};
    return out.insert(address, raw, why);
}
QString firmwareSummary(const Firmware &fw) {
    return QString("0x%1 – 0x%2    %3 B    %4 段    空洞 %5 B")
        .arg(hx(fw.low(), 8), hx(fw.end() - 1, 8))
        .arg(fw.byteCount)
        .arg(fw.segments.size())
        .arg(fw.end() - fw.low() - fw.byteCount);
}
QString compareFirmware(const Firmware &a, const Firmware &b) {
    quint64 differences = 0;
    QString detail;
    auto add = [&](quint64 pos, QString lhs, QString rhs) {
        if (++differences <= 128)
            detail += QString("0x%1      %2       %3\n").arg(hx(pos, 8), lhs, rhs);
    };
    // 分别遍历两侧的有效段，避免为可能横跨数 GiB 的地址空洞分配内存。
    for (int pass = 0; pass < 2; ++pass) {
        const auto &from = pass ? b.segments : a.segments;
        const auto &to = pass ? a.segments : b.segments;
        auto other = to.constBegin();
        for (auto it = from.cbegin(); it != from.cend(); ++it) {
            for (int j = 0; j < it.value().size(); ++j) {
                quint64 pos = quint64(it.key()) + j;
                while (other != to.cend() && quint64(other.key()) + other.value().size() <= pos)
                    ++other;
                auto v = quint8(it.value()[j]);
                if (other == to.cend() || pos < other.key()) {
                    if (pass)
                        add(pos, "--", hx(v));
                    else
                        add(pos, hx(v), "--");
                } else if (!pass) {
                    auto value = quint8(other.value()[int(pos - other.key())]);
                    if (value != v)
                        add(pos, hx(v), hx(value));
                }
            }
        }
    }
    return QString("差异 %1 B    入口记录%2    最多显示 128 处\n地址            A        B\n")
               .arg(differences)
               .arg(a.start == b.start ? "相同" : "不同") +
           detail;
}

const QString firmwareFilter = "固件 (*.hex *.ihx *.bin)";
class FirmwarePage final : public QWidget {
    QLineEdit *a = new QLineEdit, *b = new QLineEdit, *addrA = new QLineEdit("08000000"),
              *addrB = new QLineEdit("08004000");
    QLineEdit *fill = new QLineEdit("FF"), *at = new QLineEdit;
    QPlainTextEdit *view = terminal();
    QLabel *status = hint("选择文件 A 可转换或查看地址。选择文件 B 后可比较或预览合并结果。");
    Firmware current;
    bool read(QLineEdit *path, QLineEdit *addr, Firmware &fw) {
        QString why;
        if (!loadFirmware(path->text(), addr->text(), fw, why)) {
            warn(this, why);
            return false;
        }
        return true;
    }
    void clear() {
        current = {};
        view->clear();
        at->clear();
        status->setText("文件或地址已变更，请重新预览。");
    }
    void showData() {
        if (!current.byteCount)
            return;
        bool valid;
        quint64 start = at->text().trimmed().toUInt(&valid, 16);
        if (!valid) {
            warn(this, "请输入十六进制地址。");
            return;
        }
        QString content;
        for (int i = 0; i < 32 && start < current.end(); ++i, start += 16) {
            QString ascii;
            content += "0x" + hx(start, 8) + "  ";
            for (int j = 0; j < 16; ++j) {
                quint8 byte = 0;
                bool ok = current.hasByte(start + j, byte);
                content += (ok ? hx(byte) : "--") + " ";
                ascii += ok && byte >= 32 && byte < 127 ? QChar(byte) : QChar('.');
            }
            content += " " + ascii + "\n";
        }
        view->setPlainText(content.isEmpty() ? "超出地址范围。" : content);
    }
    void load(int mode) {
        clear();
        Firmware left, right;
        if (!read(a, addrA, left))
            return;
        if (mode != 0 && !read(b, addrB, right))
            return;
        if (mode == 1) {
            status->setText("A   " + firmwareSummary(left) + "\nB   " + firmwareSummary(right));
            view->setPlainText(compareFirmware(left, right));
            return;
        }
        if (mode == 2) {
            QString why;
            for (auto it = right.segments.cbegin(); it != right.segments.cend(); ++it)
                if (!left.insert(it.key(), it.value(), why)) {
                    warn(this, "无法合并，" + why);
                    return;
                }
            if (!left.start.isEmpty() && !right.start.isEmpty() && left.start != right.start) {
                warn(this, "两个 HEX 含不同的入口地址。");
                return;
            }
            if (left.start.isEmpty())
                left.start = right.start;
        }
        current = left;
        at->setText(hx(current.low(), 8));
        status->setText((mode == 2 ? "A + B    " : "A    ") + firmwareSummary(current));
        showData();
    }
    void exportFile(bool bin) {
        if (!current.byteCount) {
            warn(this, "请先预览文件 A 或合并结果。");
            return;
        }
        QByteArray bytes;
        if (bin) {
            auto size = current.end() - current.low();
            if (size > 128 * 1024 * 1024) {
                warn(this, "跨度超过 128 MiB，请使用 HEX 保留稀疏地址。");
                return;
            }
            auto pad = parseBytes(fill->text());
            if (pad.size() != 1) {
                warn(this, "请输入单字节 HEX 填充值。");
                return;
            }
            if (!current.start.isEmpty() &&
                WebDialog::question(this, "确认转换",
                                    "BIN 只包含数据，入口记录和起始地址需另行保存。继续？") != WebDialog::Yes)
                return;
            bytes = QByteArray(qsizetype(size), pad[0]);
            for (auto it = current.segments.cbegin(); it != current.segments.cend(); ++it)
                std::memcpy(bytes.data() + (it.key() - current.low()), it.value().constData(),
                            it.value().size());
        } else
            bytes = asIntelHex(current);
        auto path = QFileDialog::getSaveFileName(window(), "另存固件",
                                                 "firmware_" + hx(current.low(), 8) + (bin ? ".bin" : ".hex"),
                                                 bin ? "二进制 (*.bin)" : "Intel HEX (*.hex)");
        if (path.isEmpty())
            return;
        if (QFileInfo(path) == QFileInfo(a->text()) || QFileInfo(path) == QFileInfo(b->text())) {
            warn(this, "请使用新的文件名以保留源文件。");
            return;
        }
        if (writeFile(this, path, bytes))
            status->setText("已保存 " + path + "    " + firmwareSummary(current));
    }

public:
    FirmwarePage() {
        auto *box = new QVBoxLayout(this);
        auto *first = pathLine(this, "文件 A", a, firmwareFilter);
        auto *second = pathLine(this, "文件 B", b, firmwareFilter);
        for (auto *e : {addrA, addrB, at})
            e->setMaximumWidth(128);
        fill->setMaximumWidth(65);
        first->addWidget(new QLabel("BIN 地址"));
        first->addWidget(addrA);
        second->addWidget(new QLabel("BIN 地址"));
        second->addWidget(addrB);
        box->addLayout(first);
        box->addLayout(second);
        box->addLayout(line({action("预览 A", [this] { load(0); }), action("比较 A / B", [this] { load(1); }),
                             action("预览合并", [this] { load(2); }), new QLabel("地址 0x"), at,
                             action("定位", [this] { showData(); })},
                            true));
        box->addWidget(status);
        view->setLineWrapMode(QPlainTextEdit::NoWrap);
        view->setPlaceholderText("每行显示 16 字节，-- 表示空洞。HEX 输入会验证每条记录的校验和。");
        box->addWidget(view, 1);
        box->addLayout(
            line({new QLabel("空洞填充值"), fill, action("另存 BIN", [this] { exportFile(true); }),
                  action("另存 Intel HEX", [this] { exportFile(false); }),
                  action("复制预览", [this] { QApplication::clipboard()->setText(view->toPlainText()); })},
                 true));
        for (auto *e : {a, b, addrA, addrB})
            connect(e, &QLineEdit::textChanged, this, &FirmwarePage::clear);
        connect(at, &QLineEdit::returnPressed, this, &FirmwarePage::showData);
    }
};

QWidget *makeFirmwarePage() {
    return new FirmwarePage;
}

bool testFirmware(QString *error) {
    auto fail = [&](QString message) {
        if (error)
            *error = message;
        return false;
    };
    const auto raw = QByteArray::fromHex("8161ce13b434862f4c2ced461e678ad79396cb2cff1c3fc7743db858cc702352");
    QString why;
    Firmware fw, parsed;
    if (!fw.insert(0x0800fffc, raw, why) || !fw.insert(0x08020000, raw, why) ||
        fw.insert(0x08020001, raw, why))
        return fail("固件冲突");
    auto file = asIntelHex(fw);
    if (!parseHex(file, parsed, why) || parsed.segments != fw.segments)
        return fail("HEX 跨区 " + why);
    file[2] = 'F';
    if (parseHex(file, parsed, why))
        return fail("接受了损坏的 HEX");
    return true;
}

} // namespace wt::tools_private
