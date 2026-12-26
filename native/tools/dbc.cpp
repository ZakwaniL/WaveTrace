#include "common_p.h"
#include "release.h"
#include "session/session.h"
#include "web/canvas_model.h"
#include <QBuffer>
#include <QMap>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace wt::tools_private {

// 先按 DBC 位序提取整数，再做符号扩展和物理量换算。不支持的复用形式会明确报错。
struct DbcSignal {
    QString name, unit;
    int start = 0, bits = 0;
    bool little = false, negative = false, multiplexer = false;
    qint64 selector = -1;
    double factor = 1, bias = 0;
    bool extract(const QByteArray &bytes, quint64 &raw) const {
        raw = 0;
        int index = start;
        for (int i = 0; i < bits; ++i) {
            if (index < 0 || index >= bytes.size() * 8)
                return false;
            quint64 bit = (quint8(bytes.at(index / 8)) >> (index % 8)) & 1;
            raw |= bit << (little ? i : bits - 1 - i);
            // Motorola 位序在字节内递减，跨字节时由 bit 0 跳到下一字节的 bit 15。
            index += little ? 1 : index % 8 ? -1 : 15;
        }
        return true;
    }
    double physical(quint64 raw) const {
        if (negative && (raw & (quint64(1) << (bits - 1)))) {
            const quint64 mask = std::numeric_limits<quint64>::max() >> (64 - bits);
            return -(double((~raw) & mask) + 1) * factor + bias;
        }
        return double(raw) * factor + bias;
    }
};
struct DbcFrame {
    QString name;
    int dlc = 0;
    QVector<DbcSignal> fields;
    int mux = -1;
};
using DbcMap = QMap<quint32, DbcFrame>;

QString parseDbc(const QString &source, DbcMap &db) {
    db.clear();
    static const QRegularExpression msg(R"(^BO_\s+(\d+)\s+([^:\s]+)\s*:\s*(\d+)\s+)");
    static const QRegularExpression sg(
        R"dbc(^SG_\s+(\w+)(?:\s+(M|m\d+))?\s*:\s*(\d+)\|(\d+)@([01])([+-])\s*\(\s*([^,]+),\s*([^)]+)\)\s*\[[^\]]*\]\s*"([^"]*)")dbc");
    DbcFrame *frame = nullptr;
    int row = 0;
    const auto lines = source.split('\n');
    for (auto s : lines) {
        ++row;
        s = s.trimmed();
        auto bad = [&](QString why) { return QString("DBC 第 %1 行 · %2").arg(row).arg(why); };
        if (s.startsWith("BO_ ") || s.startsWith("BO_\t")) {
            auto m = msg.match(s);
            if (!m.hasMatch())
                return bad("报文定义格式不符。");
            bool ok = false;
            auto id = m.captured(1).toUInt(&ok);
            if (!ok || id & 0x60000000u || db.contains(id))
                return bad("无效或重复的 CAN ID。");
            if (id > 0x7ff && !(id & 0x80000000u))
                id |= 0x80000000u;
            if (db.contains(id))
                return bad("扩展 CAN ID 重复。");
            auto len = m.captured(3).toInt(&ok);
            if (!ok || len < 1 || len > 64)
                return bad("DLC 需为 1 至 64 字节。");
            frame = &db[id];
            frame->name = m.captured(2);
            frame->dlc = len;
        } else if (s.startsWith("SG_ ") || s.startsWith("SG_\t")) {
            auto m = sg.match(s);
            if (!m.hasMatch() || !frame)
                return bad("信号定义或复用类型不受支持。");
            DbcSignal sig;
            sig.name = m.captured(1);
            sig.unit = m.captured(9);
            bool ok;
            sig.start = m.captured(3).toInt(&ok);
            if (!ok)
                return bad("起始位无效。");
            sig.bits = m.captured(4).toInt(&ok);
            if (!ok || sig.bits < 1 || sig.bits > 64)
                return bad("位宽需为 1 至 64 位。");
            sig.little = m.captured(5) == "1";
            sig.negative = m.captured(6) == "-";
            sig.factor = m.captured(7).toDouble(&ok);
            if (!ok || !std::isfinite(sig.factor))
                return bad("比例无效。");
            sig.bias = m.captured(8).toDouble(&ok);
            if (!ok || !std::isfinite(sig.bias))
                return bad("偏移无效。");
            if (m.captured(2) == "M") {
                if (frame->mux >= 0)
                    return bad("不支持多级复用。");
                sig.multiplexer = true;
                frame->mux = int(frame->fields.size());
            } else if (m.captured(2).startsWith('m')) {
                sig.selector = m.captured(2).mid(1).toLongLong(&ok);
                if (!ok)
                    return bad("复用值无效。");
            }
            quint64 bits;
            if (!sig.extract(QByteArray(frame->dlc, 0), bits))
                return bad("信号超出 DLC。");
            frame->fields.push_back(sig);
        } else if (s.startsWith("SG_MUL_VAL_ ") || s.startsWith("SIG_VALTYPE_ "))
            return bad("不支持扩展复用或浮点位模式。");
    }
    for (const auto &item : db)
        if (item.mux < 0)
            for (const auto &f : item.fields)
                if (f.selector >= 0)
                    return "缺少复用选择器。";
    return db.isEmpty() ? "没有找到 BO_ 报文定义。" : QString();
}

struct BusTrend final : public QWidget, public WebCanvas::Source {
    QVector<double> y;
    BusTrend() {
        setProperty("webCanvas", "dbc");
        setMinimumHeight(76);
    }
    QJsonObject plotData() const override {
        return {{"points", WebCanvas::trend(y)}, {"count", int(y.size())}};
    }
};

const QString demoDbc = QStringLiteral("BO_ 291 Power: 8 ECU\n"
                                       " SG_ Voltage : 0|16@1+ (0.001,0) [0|65.535] \"V\" PC\n"
                                       " SG_ Temp : 23|16@0- (0.1,0) [-50|200] \"degC\" PC");
const QString demoCandump = QStringLiteral("(0.0) can0 123#E40C00FC00000000\n"
                                           "(0.1) can0 123#E30C00FF00000000\n"
                                           "(0.2) can0 123#DC0A010200000000\n"
                                           "(0.3) can0 123#1C0C010900000000\n"
                                           "(0.4) can0 123#E40C010100000000");

static QString decodeFileText(const QByteArray &bytes) {
    return bytes.isValidUtf8() ? QString::fromUtf8(bytes) : QString::fromLatin1(bytes);
}

static QString readCanTrace(const QString &name, const QByteArray &bytes, QString &text) {
    // 纯文本 candump 无需文件头。以 JSON 开头的记录即便改过扩展名，也必须通过 WTR 校验。
    auto prefix = QByteArrayView(bytes).trimmed();
    if (prefix.startsWith("\xef\xbb\xbf"))
        prefix = prefix.sliced(3).trimmed();
    if (!name.endsWith(".wtr", Qt::CaseInsensitive) && !prefix.startsWith('{')) {
        text = decodeFileText(bytes);
        return {};
    }
    QBuffer input;
    input.setData(bytes);
    input.open(QIODevice::ReadOnly);
    QVector<Event> events;
    QJsonObject config;
    QString error;
    if (!loadCapture(input, CaptureFormat::Trace, events, config, error))
        return error;
    QStringList converted;
    static const QRegularExpression id(R"(\bCAN\s+([0-9A-Fa-f]{1,8})\b)");
    for (const auto &event : std::as_const(events)) {
        if (event.dir != "RX" || event.data.isEmpty())
            continue;
        const auto match = id.match(event.note);
        if (match.hasMatch())
            converted << QString("(%1) can0 %2#%3")
                             .arg(event.time)
                             .arg(match.captured(1), QString::fromLatin1(event.data.toHex().toUpper()));
    }
    if (converted.isEmpty())
        return "未找到带有 CAN ID 的 RX 记录。";
    text = converted.join('\n');
    return {};
}

class DbcPage final : public QWidget {
    QPlainTextEdit *spec = terminal(false), *trace = terminal(false), *output = terminal();
    QLabel *status = hint("");
    QComboBox *series = new QComboBox;
    BusTrend *trend = new BusTrend;
    QMap<QString, QVector<double>> values;
    QByteArray rows;
    void reset() {
        values.clear();
        series->clear();
        output->clear();
        rows.clear();
        trend->y.clear();
        status->setText("请重新解码。");
    }
    void load(bool dbc) {
        auto name = QFileDialog::getOpenFileName(window(), dbc ? "导入 DBC" : "导入 CAN 记录", {},
                                                 dbc ? "CAN 数据库 (*.dbc)"
                                                     : "记录 (*.log *.txt *.wtr);;所有文件 (*)");
        if (name.isEmpty())
            return;
        QFile file(name);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) {
            warn(this, "请使用 4 MiB 以内的文件或记录片段。");
            return;
        }
        const auto bytes = file.readAll();
        if (dbc) {
            spec->setPlainText(decodeFileText(bytes));
            return;
        }
        QString text;
        const auto error = readCanTrace(name, bytes, text);
        if (!error.isEmpty())
            return warn(this, error);
        trace->setPlainText(text);
    }
    void decode() {
        reset();
        DbcMap db;
        auto problem = parseDbc(spec->toPlainText(), db);
        if (!problem.isEmpty()) {
            status->setText(problem);
            return;
        }
        static const QRegularExpression rec(
            R"(^(?:\(([+\-0-9.eE]+)\)\s*)?(?:[\w.-]+\s+)?([0-9A-Fa-f]{1,8})#(?:#[0-9A-Fa-f])?([0-9A-Fa-f]+)$)");
        const auto lines = trace->toPlainText().split('\n');
        int matched = 0, skipped = 0, decoded = 0;
        QStringList preview;
        rows = "timestamp,id,frame,signal,value,unit\r\n";
        for (auto line : lines) {
            line = line.trimmed();
            if (line.isEmpty())
                continue;
            auto m = rec.match(line);
            if (!m.hasMatch() || m.captured(3).size() % 2 || m.captured(3).size() > 128) {
                ++skipped;
                continue;
            }
            auto id = m.captured(2).toUInt(nullptr, 16);
            if (id > 0x7ff || m.captured(2).size() == 8)
                id |= 0x80000000u;
            auto item = db.constFind(id);
            if (item == db.cend()) {
                ++skipped;
                continue;
            }
            auto bytes = QByteArray::fromHex(m.captured(3).toLatin1());
            if (bytes.size() != item->dlc) {
                ++skipped;
                continue;
            }
            quint64 mux = 0;
            if (item->mux >= 0)
                item->fields.at(item->mux).extract(bytes, mux);
            QStringList sample;
            for (const auto &field : item->fields) {
                if (field.selector >= 0 && quint64(field.selector) != mux)
                    continue;
                quint64 raw;
                if (!field.extract(bytes, raw))
                    continue;
                auto v = field.physical(raw);
                if (!std::isfinite(v))
                    continue;
                QString label = m.captured(2).toUpper() + " · " + field.name + " " + field.unit;
                values[label] << v;
                if (matched < 500)
                    sample << field.name + " " + describe(v) + " " + field.unit;
                auto csv = [](QString s) {
                    s.replace("\"", "\"\"");
                    if (!s.isEmpty() && QString("+-=@").contains(s.front()))
                        s.prepend('\'');
                    return "\"" + s + "\"";
                };
                rows += (csv(m.captured(1)) + ",0x" + m.captured(2).toUpper() + "," + csv(item->name) + "," +
                         csv(field.name) + "," + QString::number(v, 'g', 16) + "," + csv(field.unit) + "\r\n")
                            .toUtf8();
                if (++decoded > 250000 || rows.size() > 32 * 1024 * 1024) {
                    reset();
                    status->setText("最多 25 万条信号或 32 MiB 结果，请缩小记录范围。");
                    return;
                }
            }
            if (++matched <= 500)
                preview << m.captured(1) + "   0x" + m.captured(2).toUpper() + "   " + sample.join("     ");
        }
        status->setText(QString("解码 %1 帧    跳过 %2 帧（格式、ID 或 DLC 不符）    按采样顺序绘制")
                            .arg(matched)
                            .arg(skipped));
        if (matched > 500)
            preview << "仅预览前 500 帧，CSV 包含全部结果。";
        output->setPlainText(preview.join('\n'));
        series->addItems(values.keys());
        series->setCurrentIndex(series->findText("123 · Voltage V") >= 0 ? series->findText("123 · Voltage V")
                                                                         : 0);
    }

public:
    DbcPage() {
        auto *box = new QVBoxLayout(this);
        box->addLayout(
            line({action("导入 DBC", [this] { load(true); }), action("导入记录", [this] { load(false); }),
                  action("示例",
                         [this] {
                             spec->setPlainText(demoDbc);
                             trace->setPlainText(demoCandump);
                             decode();
                         }),
                  action("解码", [this] { decode(); }),
                  action("导出 CSV",
                         [this] {
                             if (values.isEmpty()) {
                                 warn(this, "没有可导出的信号。");
                                 return;
                             }
                             writeFile(this,
                                       QFileDialog::getSaveFileName(window(), "导出 CAN 信号", "signals.csv"),
                                       "\xEF\xBB\xBF" + rows);
                         })},
                 true));
        box->addWidget(hint("左侧为 DBC 整数信号，右侧为 candump 日志或 ID#HEX，每帧一行。可导入含 CAN "
                            "来源的 WaveTrace 录制。"));
        box->addLayout(line({spec, trace}), 1);
        box->addLayout(line({series, status}));
        box->addWidget(trend, 1);
        box->addWidget(output, 1);
        connect(series, &QComboBox::currentTextChanged, this,
                [this](QString key) { trend->y = values.value(key); });
        for (auto *e : {spec, trace})
            connect(e, &QPlainTextEdit::textChanged, this, &DbcPage::reset);
        spec->setPlainText(demoDbc);
        trace->setPlainText(demoCandump);
        decode();
    }
};

QWidget *makeDbcPage() {
    return new DbcPage;
}

bool testDbc(QString *error) {
    auto fail = [&](QString message) {
        if (error)
            *error = message;
        return false;
    };
    DbcMap db;
    if (!parseDbc(demoDbc, db).isEmpty() || db[0x123].fields.size() != 2)
        return fail("DBC 定义导入");
    auto bytes = QByteArray::fromHex("DC0AFF9C00000000");
    quint64 num;
    if (!db[0x123].fields.at(0).extract(bytes, num) || num != 2780 ||
        !db[0x123].fields.at(1).extract(bytes, num) || db[0x123].fields.at(1).physical(num) != -10)
        return fail("DBC Intel/Motorola 解码");
    if (parseDbc("BO_ 33 Test: 1 MCU\n SG_ V : 7|16@1+ (1,0) [0|1] \"\" PC", db).isEmpty())
        return fail("DBC 字段越界");
    QString log;
    if (!readCanTrace("trace.log", demoCandump.toUtf8(), log).isEmpty() || log != demoCandump)
        return fail("candump 原文导入");
    const QByteArray rx = R"({"t":100,"dir":"RX","note":"CAN 123","data":"3Ao="})";
    const QByteArray tx = R"({"t":101,"dir":"TX","note":"CAN 123","data":"3Ao="})";
    const auto header = QJsonDocument(QJsonObject{{"format", WaveTraceRelease::recordingFormat}})
                            .toJson(QJsonDocument::Compact);
    if (!readCanTrace("trace.WTR", header + '\n' + rx + '\n' + tx, log).isEmpty() ||
        log != "(100) can0 123#DC0A")
        return fail("DBC 导入 WTR 接收记录");
    const auto old = QByteArray("{\"format\":\"obsolete\"}\n") + rx;
    const auto legacy = QByteArray("{\"format\":\"WaveTrace-1.0.0\"}\n") + rx;
    for (const auto &file : {"trace.WTR", "trace.log"})
        for (const auto &invalid : {old, legacy, rx})
            if (!readCanTrace(file, invalid, log).contains(WaveTraceRelease::recordingFormat))
                return fail("DBC 未拒绝不支持的录制格式");
    if (!readCanTrace("trace.wtr", demoCandump.toUtf8(), log).contains(WaveTraceRelease::recordingFormat))
        return fail("DBC 未校验 WTR 文件头");
    return true;
}

} // namespace wt::tools_private
