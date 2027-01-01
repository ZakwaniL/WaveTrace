#include "streamdecoder.h"
#include "hex_input.h"
#include "checksum.h"
#include "modbus.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <cmath>
#include <cstring>

namespace WaveProtocol {
const Bytes floatTail = Bytes::fromHex("0000807f");
const QStringList modes = {"auto",  "text",       "template",     "justfloat", "binary",
                           "modbus-rtu", "modbus-ascii", "modbus-tcp"};
const QStringList mbModes = modes.mid(5);
const QString numberPattern = R"([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)";
const QString namePattern = R"([\p{L}_][\p{L}\d_.-]{0,31})";

QString hex(const Bytes &b) {
    return QString::fromLatin1(b.toHex(' ').toUpper());
}
QString hnum(quint64 v, int digits) {
    return QString::number(v, 16).rightJustified(digits, '0').toUpper();
}
Bytes parseHex(QString s) {
    return parseHexInput(s, true);
}
Bytes packed(quint64 value, int count, bool little) {
    Bytes out(count, 0);
    for (int i = 0; i < count; ++i) {
        out[little ? i : count - 1 - i] = char(value & 255);
        value >>= 8;
    }
    return out;
}
int byte(const Bytes &data, int i) {
    return quint8(data.at(i));
}
int word(const Bytes &data, int i) {
    return qFromBigEndian<quint16>(data.constData() + i);
}
Bytes crc16(const Bytes &data) {
    return packed(wt_modbus_crc(data.constData(), data.size()), 2, true);
}
static Bytes checkBytes(const Bytes &data, int kind) {
    if (kind == 0)
        return {};
    if (kind == 5)
        return packed(wt_lrc(data.constData(), data.size()), 1);
    const auto &spec = wt_crc_catalog[kind == 1 ? 0 : kind == 2 ? 4 : kind == 3 ? 11 : 17];
    return packed(wt_crc(data.constData(), data.size(), &spec), spec.width / 8, kind == 1 || kind == 3);
}

int Field::bytes() const {
    if (type.startsWith("bit"))
        return 1;
    return type.mid(1).toInt() / 8;
}

double Field::read(const Bytes &raw, bool little) const {
    quint64 n = 0;
    int width = bytes();
    for (int i = 0; i < width; ++i)
        n = (n << 8) | byte(raw, start + (little ? width - i - 1 : i));
    double x = double(n);
    if (type == "f32") {
        float f;
        quint32 bits = quint32(n);
        std::memcpy(&f, &bits, sizeof(f));
        x = f;
    } else if (type == "f64") {
        std::memcpy(&x, &n, sizeof(x));
    } else if (type.startsWith("i") && (n & (quint64(1) << (width * 8 - 1)))) {
        x -= double(quint64(1) << (width * 8));
    } else if (type.startsWith("bit")) {
        x = (n >> type.right(1).toInt()) & 1;
    }
    return x * scale + bias;
}

int BinaryFormat::length(const Bytes &data) const {
    if (!lengthWidth)
        return fixed;
    if (data.size() < lengthAt + lengthWidth)
        return 0;
    int value = lengthWidth == 1 ? byte(data, lengthAt)
                : little         ? qFromLittleEndian<quint16>(data.constData() + lengthAt)
                                 : word(data, lengthAt);
    return value + extra;
}

DecodedFrame BinaryFormat::decode(const Bytes &raw) const {
    DecodedFrame f;
    f.raw = raw;
    const int checkSize[] = {0, 2, 2, 4, 1, 1};
    int end = int(raw.size()) - checkSize[check];
    if (end < sync.size() || (check && checkFrom >= end)) {
        f.error = "帧长不足，无法校验";
        return f;
    }
    if (check) {
        Bytes expected = checkBytes(raw.mid(checkFrom, end - checkFrom), check);
        if (expected != raw.mid(end)) {
            f.error = (check == 5 ? QStringLiteral("LRC ") : QStringLiteral("CRC ")) +
                      QString("校验失败 · 期望 %1 · 收到 %2").arg(hex(expected), hex(raw.mid(end)));
            return f;
        }
    }
    QStringList parts;
    for (const Field &field : fields) {
        if (field.start + field.bytes() > end) {
            f.error = "字段越界 · " + field.name;
            f.values.clear();
            return f;
        }
        double v = field.read(raw, little);
        if (!std::isfinite(v)) {
            f.error = "浮点溢出 · " + field.name;
            f.values.clear();
            return f;
        }
        f.values.insert(field.name, v);
        parts << field.name + "=" + QString::number(v, 'g', 9) + field.unit;
    }
    f.description = parts.join("   ");
    return f;
}

bool TemplateFormat::compile(const QString &line) {
    names.clear();
    static const Regex token("\\{(" + namePattern + ")\\}");
    auto it = token.globalMatch(line);
    int start = 0;
    QString p = "^";
    auto literal = [](QString part) {
        static const Regex ws("\\s+");
        QStringList words = part.split(ws);
        for (QString &s : words)
            s = Regex::escape(s);
        return words.join("\\s*");
    };
    while (it.hasNext()) {
        const auto m = it.next();
        if (names.contains(m.captured(1)) || names.size() >= 32)
            return false;
        names << m.captured(1);
        // 两个数值间唯一的空白分隔符不能省略，否则 "123" 会被回溯拆成 12 和 3。
        const auto part = line.mid(start, m.capturedStart() - start);
        p += start && !part.isEmpty() && part.trimmed().isEmpty() ? QStringLiteral("\\s+") : literal(part);
        p += "(" + numberPattern + ")";
        start = int(m.capturedEnd());
    }
    pattern = Regex(p + literal(line.mid(start)) + "$");
    return !names.isEmpty() && pattern.isValid();
}

static DecodedFrame textFrame(const Bytes &raw, const TemplateFormat *format) {
    DecodedFrame f;
    f.raw = raw;
    QString line = QString::fromUtf8(raw).trimmed();
    f.description = line.left(256);
    if (line.isEmpty() || line.startsWith('#') || line.startsWith("//"))
        return f;
    auto insert = [&](const QString &name, double x) {
        if (std::isfinite(x) && f.values.size() < 32)
            f.values[name] = x;
    };
    if (format) {
        const auto m = format->pattern.match(line);
        if (!m.hasMatch())
            f.error = "与模板不匹配";
        else
            for (int i = 0; i < format->names.size(); ++i)
                insert(format->names[i], m.captured(i + 1).toDouble());
    } else if (line.startsWith('{') || line.startsWith('[')) {
        auto doc = QJsonDocument::fromJson(raw);
        if (doc.isNull())
            f.error = "无效 JSON";
        const auto obj = doc.object();
        for (auto it = obj.begin(); it != obj.end(); ++it)
            if (it.value().isDouble())
                insert(it.key(), it.value().toDouble());
        int i = 0;
        for (const auto &v : doc.array()) {
            ++i;
            if (v.isDouble())
                insert(QString("CH%1").arg(i), v.toDouble());
        }
    } else {
        // 不完整的指数不能回退成合法前缀（例如 ts=99e+ 不能发布为 99）。
        // eV、e/s、e⁻/s 等单位可紧接数值。带负号的速率单位须有明确的分母。
        static const Regex pair("(" + namePattern + ")\\s*[:=]\\s*(" + numberPattern +
                                R"()(?![\d.]|[eE](?![\p{L}_]|[⁻−-]?/\p{L})))");
        auto it = pair.globalMatch(line);
        while (it.hasNext()) {
            auto m = it.next();
            insert(m.captured(1), m.captured(2).toDouble());
        }
        if (f.values.isEmpty()) {
            // 逗号和分号之间的空列占用通道编号，连续空白仍然只分隔两个值。
            static const Regex columns("[,;]"), spaces("\\s+");
            int channel = 0;
            for (const auto &column : line.split(columns, Qt::KeepEmptyParts)) {
                const auto items = column.split(spaces, Qt::SkipEmptyParts);
                if (items.isEmpty())
                    ++channel;
                for (const auto &item : items) {
                    bool ok;
                    const double x = item.toDouble(&ok);
                    if (!ok) {
                        f.values.clear();
                        return f;
                    }
                    insert(QString("CH%1").arg(++channel), x);
                }
            }
        }
    }
    return f;
}

static constexpr int maxFloatFrame = 9 * 4; // 8 个 float32 与一个尾标

static int completeFloatEnd(const Bytes &data, int start) {
    for (int i = start; i + 4 <= start + maxFloatFrame && i + 4 <= data.size(); i += 4) {
        if (!std::memcmp(data.constData() + i, floatTail.constData(), 4))
            return i == start ? -1 : i;
        if (!std::isfinite(qFromLittleEndian<float>(data.constData() + i)))
            break;
    }
    return -1;
}

static int floatEnd(const Bytes &data, bool boundary) {
    const int first = int(data.indexOf(floatTail));
    if (first < 0 || first % 4 == 0 || first >= maxFloatFrame - 4)
        return first;
    // 两个有限浮点数之间也可能恰好出现尾标。优先匹配当前帧中对齐的完整尾标，
    // 收到半帧时保留全部字节，超出最大帧长或到达报文边界后再按坏帧重新同步。
    const int aligned = completeFloatEnd(data, 0);
    if (aligned >= 0)
        return aligned;
    return boundary || data.size() >= maxFloatFrame ? first : -1;
}

static bool autoTextLine(const Bytes &data, int end, bool boundary) {
    if (end < 0 && data.size() > maxFloatFrame)
        return true;
    const bool binary = end >= 4 && end < maxFloatFrame && completeFloatEnd(data, 0) == end;
    bool content = false;
    for (int i = 0; i < (end < 0 ? data.size() : end); ++i) {
        const int c = byte(data, i);
        if (c == '\n') {
            // 一个完整的浮点帧也可能以 "1\n" 开头。若能拆成文本行和独立的
            // 浮点帧则保留文本，否则完整浮点帧优先。普通非空文本行无需等下一批。
            if ((!binary && (content || boundary || data.size() >= maxFloatFrame)) ||
                completeFloatEnd(data, i + 1) >= 0)
                return true;
        } else if (c != '\t' && c != '\r' && c != ' ') {
            if (c < 32)
                return false;
            content = true;
        }
    }
    return false;
}

static DecodedFrame justFloat(const Bytes &raw) {
    DecodedFrame f;
    f.raw = raw;
    if (raw.size() < 8 || raw.size() > maxFloatFrame || raw.size() % 4)
        f.error = "JustFloat 需要 1–8 个 float32";
    else {
        for (int i = 0; i < raw.size() - 4; i += 4) {
            float x = qFromLittleEndian<float>(raw.constData() + i);
            if (!std::isfinite(x)) {
                f.error = "JustFloat 无效浮点数";
                f.values.clear();
                break;
            }
            f.values[QString("CH%1").arg(i / 4 + 1)] = x;
        }
    }
    f.description = QString("JustFloat · %1 通道").arg(f.values.size());
    return f;
}

Frames Stream::feed(const Bytes &data, bool messageBoundary) {
    Frames frames;
    // 一条 MQTT 消息、UDP 数据报或设备报告不能和下一来源的内容拼接。
    if (messageBoundary)
        pending.clear();
    if (data.isEmpty())
        return frames;
    if (!invalid.isEmpty())
        return {{data, {}, QString(), invalid}};
    pending += data;
    auto pop = [&](int n) {
        Bytes raw = pending.left(n);
        pending.remove(0, n);
        return raw;
    };
    auto lost = [&](int n, const QString &why) {
        Bytes raw = pop(n);
        if (!frames.isEmpty() && frames.back().error == why)
            frames.back().raw += raw;
        else
            frames.push_back({raw, {}, QString(), why});
    };
    int link = int(mbModes.indexOf(mode));
    while (!pending.isEmpty()) {
        if (mode == "binary") {
            int start = binary.sync.isEmpty() ? 0 : int(pending.indexOf(binary.sync));
            if (start != 0) {
                if (start < 0) {
                    int keep = qMin(int(binary.sync.size()) - 1, int(pending.size()));
                    while (keep > 0 && !pending.endsWith(binary.sync.left(keep)))
                        --keep;
                    start = int(pending.size()) - keep;
                }
                if (start <= 0)
                    break;
                lost(start, "已跳过帧头前的噪声");
                continue;
            }
            int length = binary.length(pending);
            if (length == 0 && pending.size() < binary.lengthAt + binary.lengthWidth)
                break;
            if (length < qMax(int(binary.sync.size()),
                              binary.lengthWidth ? binary.lengthAt + binary.lengthWidth : 1) ||
                length > 8192) {
                lost(1, "帧长度异常");
                continue;
            }
            int next = binary.sync.isEmpty() ? -1 : int(pending.indexOf(binary.sync, 1));
            if (pending.size() < length) {
                // 长度字段损坏时，只有下一个候选帧完整且校验通过才提前重新同步。
                bool recovered = false;
                for (int candidates = 0; binary.check && next > 0 && candidates < 16; ++candidates) {
                    const auto tail = pending.mid(next);
                    int n = binary.length(tail);
                    if (n >= qMax(int(binary.sync.size()), binary.lengthWidth ? binary.lengthAt + binary.lengthWidth : 1) &&
                        n <= 8192 && n <= tail.size() &&
                        binary.decode(tail.left(n)).error.isEmpty()) {
                        lost(next, "截断帧 · 已重新同步");
                        recovered = true;
                        break;
                    }
                    next = int(pending.indexOf(binary.sync, next + 1));
                }
                if (recovered)
                    continue;
                break;
            }
            auto frame = binary.decode(pending.left(length));
            if (!frame.error.isEmpty()) {
                if (next > 0 && next < length)
                    length = next;
                else if (next < 0 && !binary.sync.isEmpty()) {
                    int keep = qMin(length - 1, int(binary.sync.size()) - 1);
                    while (keep > 0 && !frame.raw.endsWith(binary.sync.left(keep)))
                        --keep;
                    length -= keep;
                }
                frame.raw = pending.left(length);
            }
            pending.remove(0, length);
            frames << frame;
        } else if (link >= 0) {
            int size = 0;
            if (link == TCP) {
                if (pending.size() < 6)
                    break;
                size = word(pending, 4) + 6;
                if (size < 8 || size > 260 || word(pending, 2) != 0) {
                    lost(1, "无效 MBAP 报头");
                    continue;
                }
            } else if (link == ASCII) {
                if (!pending.startsWith(':')) {
                    int start = int(pending.indexOf(':'));
                    lost(start < 0 ? int(pending.size()) : start, "ASCII 帧头前的噪声");
                    continue;
                }
                size = int(pending.indexOf('\n')) + 1;
                if (!size && pending.size() > 513) {
                    lost(1, "ASCII 帧过长");
                    continue;
                }
            } else {
                size = rtuLength(pending);
                if (size < 0) {
                    lost(1, "RTU 帧长度异常");
                    continue;
                }
            }
            if (!size || pending.size() < size)
                break;
            frames << decodeModbus(pop(size), link, mbAddress).frame;
        } else {
            bool automatic = mode == "auto";
            int eol = mode == "justfloat" ? -1 : int(pending.indexOf('\n'));
            int end = automatic || mode == "justfloat" ? floatEnd(pending, messageBoundary) : -1;
            bool isText = eol >= 0 && (end < 0 || eol < end);
            if (automatic && isText)
                isText = autoTextLine(pending, end, messageBoundary);
            if (isText) {
                Bytes line = pop(eol + 1);
                if (line.size() > 8192)
                    frames.push_back({line, {}, QString(), "文本行超过 8192 字节"});
                else
                    frames << textFrame(line, mode == "template" ? &tmpl : nullptr);
            } else if (end >= 0) {
                frames << justFloat(pop(end + 4));
            } else if (messageBoundary && mode != "justfloat" && pending.size() <= 8192) {
                frames << textFrame(pop(int(pending.size())), mode == "template" ? &tmpl : nullptr);
            } else if (pending.size() > 8192) {
                lost(int(pending.size()) - maxFloatFrame, "未找到帧尾，缓冲超过 8192 字节");
            } else
                break;
        }
    }
    if (messageBoundary && !pending.isEmpty())
        lost(int(pending.size()), "报文结束时帧不完整");
    return frames;
}
} // namespace WaveProtocol
