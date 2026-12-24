#include "modbus.h"
#include "checksum.h"

namespace WaveProtocol {
const QVector<ModbusFunction> functions = {
    {1, "读线圈", {"起始地址", "数量"}, {"0", "8"}},
    {2, "读离散输入", {"起始地址", "数量"}, {"0", "8"}},
    {3, "读保持寄存器", {"起始地址", "数量"}, {"0", "2"}},
    {4, "读输入寄存器", {"起始地址", "数量"}, {"0", "1"}},
    {5, "写单线圈", {"线圈地址", "值 0 / 1"}, {"0", "1"}},
    {6, "写单寄存器", {"寄存器地址", "新值"}, {"0", "10"}},
    {7, "读异常状态", {}, {}},
    {8, "诊断", {"子功能", "数据 HEX"}, {"0", "00 00"}},
    {11, "通信事件计数器", {}, {}},
    {12, "通信事件日志", {}, {}},
    {15, "写多个线圈", {"起始地址", "数量", "位序列"}, {"0", "8", "10101010"}},
    {16, "写多个寄存器", {"起始地址", "数量", "寄存器值"}, {"0", "2", "10 11"}},
    {17, "报告从站标识", {}, {}},
    {20, "读文件记录", {"文件号, 记录号, 数量"}, {"1, 0, 2"}},
    {21, "写文件记录", {"文件号, 记录号, 值…"}, {"1, 0, 10, 11"}},
    {22, "掩码写寄存器", {"起始地址", "AND 掩码", "OR 掩码"}, {"0", "0xFFFF", "0x0000"}},
    {23, "读写多个寄存器", {"读地址", "读数量", "写地址", "写数量", "写入值"}, {"0", "2", "0", "1", "10"}},
    {24, "读 FIFO 队列", {"指针地址"}, {"0"}},
    {43, "读设备标识", {"MEI 类型", "识别码", "对象 ID", "其他数据 HEX"}, {"0x0E", "1", "0", ""}},
    {0, "自定义 PDU", {"功能码", "数据 HEX"}, {"0x41", "AA 01"}}};

namespace {
QString mbName(int code) {
    for (const auto &op : functions)
        if (op.code == code)
            return op.title;
    return "自定义 PDU";
}
const QMap<int, QString> exceptions = {
    {1, "非法功能"}, {2, "非法地址"},           {3, "非法数据值"},      {4, "设备故障"},       {5, "已确认"},
    {6, "设备忙"},   {8, "存储器奇偶校验错误"}, {10, "网关路径不可用"}, {11, "目标设备无响应"}};
int integer(const QString &s, int lo, int hi, const QString &name) {
    bool ok;
    auto t = s.trimmed();
    int n = t.toInt(&ok, t.startsWith("0x", Qt::CaseInsensitive) ? 16 : 10);
    if (!ok || n < lo || n > hi)
        throw QString("%1 需为 %2 – %3 之间的整数").arg(name).arg(lo).arg(hi);
    return n;
}
Bytes checkedHex(const QString &s) {
    Bytes data = parseHex(s);
    if (!s.trimmed().isEmpty() && data.isEmpty())
        throw QString("请按完整字节输入 HEX");
    return data;
}
QStringList tokens(const QString &s) {
    static const Regex sep("[\\s,，、]+");
    return s.split(sep, Qt::SkipEmptyParts);
}
Bytes regs(const QStringList &values, int count) {
    if (values.size() != count)
        throw QString("输入 %1 个值，与数量 %2 不匹配").arg(values.size()).arg(count);
    Bytes result;
    for (auto &v : values)
        result += packed(integer(v, 0, 65535, "寄存器值"), 2);
    return result;
}
} // namespace

Bytes buildPdu(const ModbusFunction &op, const QStringList &args, int base) {
    auto field = [&](int i, int lo = 0, int hi = 65535) {
        return integer(args.value(i), lo, hi, op.labels.value(i));
    };
    int fc = op.code;
    Bytes pdu(1, char(fc));
    auto range = [&](int i, int maxCount) {
        int address = field(i, base, 65535 + base) - base;
        int n = maxCount ? field(i + 1, 1, maxCount) : 1;
        if (address + n > 65536)
            throw QString("地址范围超过 65535");
        pdu += packed(address, 2);
        if (maxCount)
            pdu += packed(n, 2);
        return n;
    };
    switch (fc) {
    case 0:
        pdu = packed(field(0, 1, 255), 1) + checkedHex(args.value(1));
        break;
    case 1:
    case 2:
        range(0, 2000);
        break;
    case 3:
    case 4:
        range(0, 125);
        break;
    case 5:
        range(0, 0);
        pdu += packed(field(1, 0, 1) ? 0xff00 : 0, 2);
        break;
    case 6:
        range(0, 0);
        pdu += packed(field(1), 2);
        break;
    case 8:
        pdu += packed(field(0), 2) + checkedHex(args.value(1));
        break;
    case 15: {
        int count = range(0, 1968);
        const QString bits = tokens(args.value(2)).join("");
        if (bits.size() != count || bits.contains(Regex("[^01]")))
            throw QString("线圈值须为 %1 个 0 或 1").arg(count);
        Bytes bitsData((count + 7) / 8, 0);
        for (int i = 0; i < count; ++i)
            if (bits[i] == '1')
                bitsData[i / 8] = char(byte(bitsData, i / 8) | (1 << (i % 8)));
        pdu += char(bitsData.size());
        pdu += bitsData;
        break;
    }
    case 16:
    case 23: {
        if (fc == 23)
            range(0, 125);
        int n = fc == 16 ? range(0, 123) : range(2, 121);
        pdu += char(n * 2);
        pdu += regs(tokens(args.value(fc == 16 ? 2 : 4)), n);
        break;
    }
    case 20:
    case 21: {
        Bytes records;
        int replySize = 2;
        for (const QString &row : args.value(0).split(';', Qt::SkipEmptyParts)) {
            const auto items = tokens(row);
            if (items.size() < 3 || (fc == 20 && items.size() != 3))
                throw QString("每组记录包含文件号、记录号和数量或写入值");
            int file = integer(items[0], 0, 65535, "文件号");
            int offset = integer(items[1], 0, 9999, "记录号");
            int n = fc == 20 ? integer(items[2], 1, 125, "数量") : int(items.size()) - 2;
            if (offset + n > 10000)
                throw QString("文件记录范围超过 9999");
            records += char(6);
            records += packed(file, 2) + packed(offset, 2) + packed(n, 2);
            if (fc == 21)
                records += regs(items.mid(2), n);
            replySize += n * 2 + 2;
        }
        if (records.isEmpty() || records.size() > 251 || replySize > 253)
            throw QString("文件记录为空或超出 PDU 长度限制");
        pdu += char(records.size());
        pdu += records;
        break;
    }
    case 22:
        range(0, 0);
        pdu += packed(field(1), 2) + packed(field(2), 2);
        break;
    case 24:
        range(0, 0);
        break;
    case 43: {
        int type = field(0, 0, 255);
        pdu += char(type);
        if (type == 14)
            pdu += packed(field(1, 1, 4), 1) + packed(field(2, 0, 255), 1);
        else
            pdu += checkedHex(args.value(3));
        break;
    }
    }
    if (pdu.size() > 253)
        throw QString("PDU 最多 253 字节");
    return pdu;
}

// Modbus PDU 内多字节整数采用大端，RTU 帧尾的 CRC 先发低字节。
Bytes wrap(const Bytes &pdu, int link, int unit, int tid) {
    Bytes body = packed(unit, 1) + pdu;
    if (link == RTU)
        return body + crc16(body);
    if (link == TCP)
        return packed(tid, 2) + Bytes(2, 0) + packed(body.size(), 2) + body;
    body += char(wt_lrc(body.constData(), body.size()));
    return ":" + body.toHex().toUpper() + "\r\n";
}

ModbusPacket decodeModbus(const Bytes &raw, int link, int firstAddress, int direction) {
    ModbusPacket m;
    auto &f = m.frame;
    f.raw = raw;
    Bytes body;
    QString transport;
    auto ensure = [](bool ok, const QString &msg = "PDU 长度与内容不符") {
        if (!ok)
            throw msg;
    };
    try {
        if (link == RTU) {
            ensure(raw.size() >= 4 && raw.size() <= 256, "RTU 报文长度应为 4 – 256 字节");
            body = raw.chopped(2);
            ensure(crc16(body) == raw.right(2), "CRC16 错误 · 正确帧尾 " + hex(crc16(body)));
            transport = "RTU · CRC ✓";
        } else if (link == ASCII) {
            ensure(raw.startsWith(':') && raw.endsWith("\r\n") && raw.size() <= 513,
                   "ASCII 帧需以冒号起始、CRLF 结束");
            body = parseHex(QString::fromLatin1(raw.mid(1, raw.size() - 3)));
            ensure(body.size() >= 3 && raw.size() == body.size() * 2 + 3, "无效 ASCII 编码");
            ensure(wt_lrc(body.constData(), body.size()) == 0, "LRC 校验失败");
            body.chop(1);
            transport = "ASCII · LRC ✓";
        } else {
            ensure(raw.size() >= 8 && raw.size() <= 260 && word(raw, 2) == 0 &&
                       word(raw, 4) == raw.size() - 6,
                   "MBAP 协议号或长度错误");
            body = raw.mid(6);
            m.transaction = word(raw, 0);
            transport = QString("TCP · 事务 %1").arg(m.transaction);
        }
        m.unit = byte(body, 0);
        const Bytes &p = m.pdu = body.mid(1);
        int fc = m.code = byte(p, 0);
        ensure(fc != 0, "功能码不能为 0");
        int n = int(p.size());
        bool reply = direction == 2;
        QStringList details;
        f.description =
            QString("%1   站 %2   %3 %4").arg(transport).arg(m.unit).arg(hnum(fc), mbName(fc & 127));
        if (fc & 128) {
            ensure(n >= 2, "异常码缺失");
            m.response = m.exception = true;
            int code = byte(p, 1);
            f.error = QString("异常 0x%1 · %2").arg(hnum(code), exceptions.value(code, "未知异常"));
            return m;
        }
        auto addRegs = [&](int from, int count) {
            ensure(from + 2 * count <= n);
            for (int i = 0; i < count; ++i) {
                int val = word(p, from + 2 * i);
                m.registers << val;
                details << QString("R%1=%2").arg(firstAddress + i).arg(val);
            }
        };
        if (fc <= 4 || fc == 23) {
            if (!direction)
                reply = fc == 23 ? n >= 3 && byte(p, 1) == n - 2 : n != 5 || (fc <= 2 && byte(p, 1) == 3);
            if (!reply) {
                ensure(n >= 5 && (fc == 23 || n == 5));
                int qty = word(p, 3);
                ensure(qty >= 1 && qty <= (fc <= 2 ? 2000 : 125) && word(p, 1) + qty <= 65536,
                       "读取地址或数量非法");
                details << QString("地址 %1 · 数量 %2").arg(word(p, 1)).arg(qty);
                if (fc == 23) {
                    ensure(n >= 12 && byte(p, 9) == n - 10 && word(p, 7) * 2 == n - 10);
                    details << QString("写入 %1 · %2").arg(word(p, 5)).arg(hex(p.mid(10)));
                }
            } else {
                ensure(n >= 3 && byte(p, 1) == n - 2);
                if (fc <= 2) {
                    for (int i = 0; i < (n - 2) * 8; ++i)
                        m.registers << ((byte(p, 2 + i / 8) >> (i % 8)) & 1);
                    details << "位数据 " + hex(p.mid(2));
                } else {
                    ensure(n % 2 == 0 && n <= 252, "寄存器字节数应为 2 – 250 的偶数");
                    addRegs(2, (n - 2) / 2);
                }
            }
        } else if (fc == 5 || fc == 6 || fc == 22) {
            ensure(n == (fc == 22 ? 7 : 5));
            ensure(fc != 5 || word(p, 3) == 0 || word(p, 3) == 0xff00, "单线圈只接受 FF00 或 0000");
            reply = direction != 1;
            details << QString("地址 %1 · %2").arg(word(p, 1)).arg(hex(p.mid(3)));
        } else if (fc == 15 || fc == 16) {
            if (!direction)
                reply = n == 5;
            ensure(reply ? n == 5
                         : n >= 7 && byte(p, 5) == n - 6 &&
                               (fc == 15 ? (word(p, 3) + 7) / 8 : word(p, 3) * 2) == n - 6);
            details << QString("地址 %1 · 数量 %2").arg(word(p, 1)).arg(word(p, 3));
            if (!reply)
                details << hex(p.mid(6));
        } else if (fc == 7 || fc == 11 || fc == 12 || fc == 17) {
            if (!direction)
                reply = n != 1;
            if (!reply)
                ensure(n == 1);
            else if (fc == 7) {
                ensure(n == 2);
                details << "状态 " + hex(p.mid(1));
            } else if (fc == 11) {
                ensure(n == 5);
                details << QString("状态 %1 · 事件 %2").arg(word(p, 1)).arg(word(p, 3));
            } else {
                ensure(n >= (fc == 12 ? 8 : 4) && byte(p, 1) == n - 2);
                if (fc == 12)
                    details << QString("状态 %1 · 事件 %2 · 消息 %3")
                                   .arg(word(p, 2))
                                   .arg(word(p, 4))
                                   .arg(word(p, 6));
                else
                    details << QString("设备 %1 · 运行标识 %2").arg(byte(p, 2)).arg(byte(p, 3));
                details << hex(p.mid(fc == 12 ? 8 : 4));
            }
        } else if (fc == 8) {
            ensure(n >= 3);
            details << QString("子功能 %1 · %2").arg(word(p, 1)).arg(hex(p.mid(3)));
        } else if (fc == 20 || fc == 21) {
            ensure(n >= 3 && byte(p, 1) == n - 2);
            if (!direction)
                reply = fc == 20 && byte(p, 2) != 6;
            for (int i = 2; i < n;) {
                if (fc == 20 && reply) {
                    int size = byte(p, i);
                    ensure(size >= 3 && size % 2 && i + size < n && byte(p, i + 1) == 6);
                    details << "记录 " + hex(p.mid(i + 2, size - 1));
                    i += size + 1;
                } else {
                    ensure(i + 7 <= n && byte(p, i) == 6);
                    int qty = word(p, i + 5);
                    details << QString("文件 %1 · 记录 %2 · 数量 %3")
                                   .arg(word(p, i + 1))
                                   .arg(word(p, i + 3))
                                   .arg(qty);
                    i += 7;
                    if (fc == 21) {
                        ensure(i + qty * 2 <= n);
                        details << hex(p.mid(i, qty * 2));
                        i += qty * 2;
                    }
                }
            }
        } else if (fc == 24) {
            if (!direction)
                reply = n != 3;
            if (reply) {
                ensure(n >= 5 && word(p, 1) == n - 3 && word(p, 3) * 2 == n - 5);
                addRegs(5, word(p, 3));
            } else {
                ensure(n == 3);
                details << QString("指针 %1").arg(word(p, 1));
            }
        } else if (fc == 43) {
            ensure(n >= 2);
            if (byte(p, 1) == 14) {
                if (!direction)
                    reply = n != 4;
                ensure(reply ? n >= 7 : n == 4);
                details << QString("识别码 %1").arg(byte(p, 2));
                if (reply) {
                    int pos = 7;
                    for (int i = 0; i < byte(p, 6); ++i) {
                        ensure(pos + 2 <= n);
                        int size = byte(p, pos + 1);
                        ensure(pos + 2 + size <= n);
                        details << QString("ID %1 = %2")
                                       .arg(byte(p, pos))
                                       .arg(QString::fromUtf8(p.mid(pos + 2, size)));
                        pos += 2 + size;
                    }
                    ensure(pos == n);
                } else
                    details << QString("对象 %1").arg(byte(p, 3));
            } else
                details << "MEI " + hex(p.mid(1));
        } else
            details << hex(p.mid(1));
        m.response = reply;
        const bool echo = !direction && (fc == 5 || fc == 6 || fc == 8 || fc == 21 || fc == 22);
        f.description += echo ? " · 回显" : reply ? " · 响应" : " · 请求";
        if (!details.isEmpty())
            f.description += "   " + details.join("   ");
        for (int i = 0; i < m.registers.size() && i < 32; ++i)
            f.values[QString(fc <= 2 ? "B%1" : "R%1").arg(firstAddress + i)] = m.registers[i];
    } catch (const QString &why) {
        f.error = why;
        m.registers.clear();
    }
    return m;
}

int rtuLength(const Bytes &b) {
    if (b.size() < 4)
        return 0;
    const int fc = byte(b, 1);
    const int count = byte(b, 2);
    QVector<int> sizes;
    if (fc & 128)
        sizes << 5;
    else if (fc >= 1 && fc <= 4) {
        if (count > 0 && count <= 250)
            sizes << count + 5;
        sizes << 8;
    } else if (fc == 5 || fc == 6)
        sizes << 8;
    else if (fc == 7)
        sizes << 5 << 4;
    else if (fc == 11)
        sizes << 8 << 4;
    else if (fc == 12 || fc == 17)
        sizes << count + 5 << 4;
    else if (fc == 20 || fc == 21)
        sizes << count + 5;
    else if (fc == 15 || fc == 16) {
        sizes << 8;
        if (b.size() >= 7)
            sizes << byte(b, 6) + 9;
    } else if (fc == 22)
        sizes << 10;
    else if (fc == 23) {
        sizes << count + 5;
        if (b.size() >= 11)
            sizes << byte(b, 10) + 13;
    } else if (fc == 24)
        sizes << word(b, 2) + 6 << 6;
    else {
        // 诊断和厂商自定义 PDU 不一定有长度字段。
        // 完整 RTU 帧（含校验）的 CRC 余数为零，可用来寻找候选边界。
        quint16 crc = 0xffff;
        for (int i = 0; i < qMin(256, int(b.size())); ++i) {
            crc ^= byte(b, i);
            for (int k = 0; k < 8; ++k)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xa001 : 0);
            if (i >= 3 && !crc)
                return i + 1;
        }
        return b.size() >= 256 ? -1 : 0;
    }
    for (int size : sizes)
        if (size <= 256 && size <= b.size() && wt_modbus_crc(b.constData(), size) == 0)
            return size;
    int expected = sizes.first();
    if (expected > 256)
        return -1;
    if (expected > b.size())
        return 0;
    // 可能收到尚未完整的请求时，先等余下的字节再报告 CRC 错误。
    if (fc >= 1 && fc <= 4 && expected < 8 && b.size() < 8)
        return 0;
    if ((fc == 15 || fc == 16) && sizes.size() > 1 && sizes.last() > b.size())
        return 0;
    return expected;
}
} // namespace WaveProtocol
