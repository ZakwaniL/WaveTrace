#include "common_p.h"
#include "web/canvas_model.h"
#include <QCheckBox>
#include <QSet>
#include <QSlider>
#include <cmath>

namespace wt::tools_private {

// 数字采样保留文件时基，按时钟沿解码。列号从 1 开始，0 表示可选信号缺失。
struct WireState {
    double t = 0;
    bool clk = false, data = false, miso = false, select = false;
};
struct LogicOptions {
    bool spi = false, lsb = false, highCs = false;
    int mode = 0;
    int columns[5] = {1, 2, 3, 4, 5}; // 时间、SCK/SCL、MOSI/SDA、MISO、CS
};
struct BusResult {
    QVector<WireState> samples;
    QStringList events;
    QByteArray output, returned;
    int nacks = 0, partial = 0;
    bool hasMiso = false;
};

QString decodeLogic(const QByteArray &file, const LogicOptions &cfg, BusResult &result) {
    result = {};
    int lineNo = 0;
    QSet<int> used;
    for (int i = 0; i < (cfg.spi ? 5 : 3); ++i) {
        if (!cfg.columns[i] && i >= 3)
            continue;
        if (cfg.columns[i] < 1 || used.contains(cfg.columns[i]))
            return "列号冲突，请为每条线选择不同的数据列。";
        used.insert(cfg.columns[i]);
    }
    result.hasMiso = cfg.spi && cfg.columns[3];
    auto &samples = result.samples;
    bool header = false;
    for (qsizetype start = 0; start < file.size();) {
        auto next = file.indexOf('\n', start);
        if (next < 0)
            next = file.size();
        ++lineNo;
        auto row = file.mid(start, next - start).trimmed();
        start = next + 1;
        if (row.startsWith("\xEF\xBB\xBF"))
            row.remove(0, 3);
        if (row.isEmpty() || row.startsWith('#'))
            continue;
        if (row.size() > 65536)
            return "数据行过长。";
        row.replace("\"", "");
        auto cols = row.split(row.contains(',') ? ',' : row.contains(';') ? ';' : '\t');
        auto value = [&](int key) { return cols.value(cfg.columns[key] - 1).trimmed(); };
        bool ok;
        double t = value(0).toDouble(&ok);
        if (!ok && !header && samples.isEmpty() && value(0).toLower().contains("time")) {
            header = true;
            continue;
        }
        if (!ok && !header && samples.isEmpty() && !value(0).isEmpty() && value(1) != "0" &&
            value(1) != "1") {
            header = true;
            continue;
        }
        if (!ok || !std::isfinite(t) || (!samples.isEmpty() && t < samples.last().t))
            return QString("第 %1 行时间无效或逆序。").arg(lineNo);
        bool bit[5] = {};
        for (int c = 1; c < (cfg.spi ? 5 : 3); ++c) {
            if (!cfg.columns[c])
                continue;
            auto v = value(c);
            if (v != "0" && v != "1")
                return QString("第 %1 行，第 %2 列不是 0 或 1。").arg(lineNo).arg(cfg.columns[c]);
            bit[c] = (v == "1");
        }
        samples.push_back({t, bit[1], bit[2], bit[3], bit[4]});
        if (samples.size() > 1000000)
            return "单次最多导入 100 万个采样点。";
    }
    if (samples.size() < 2)
        return "至少需要两行数字采样。";
    auto event = [&](double t, QString name, QString data = QString(), QString note = QString()) {
        result.events << QString::number(t, 'g', 16) + "," + name + "," + data + "," + note;
    };
    if (cfg.spi) {
        bool rising = (cfg.mode == 0 || cfg.mode == 3);
        int bits = 0;
        quint8 tx = 0, rx = 0;
        auto active = [&](const WireState &r) { return !cfg.columns[4] || r.select == cfg.highCs; };
        for (qsizetype i = 1; i < samples.size(); ++i) {
            const auto &cur = samples.at(i);
            const auto &prev = samples.at(i - 1);
            if (!active(cur)) {
                if (bits) {
                    event(cur.t, "截断", QString::number(bits), "bit");
                    ++result.partial;
                }
                bits = tx = rx = 0;
                continue;
            }
            if (prev.clk == cur.clk || cur.clk != rising)
                continue;
            int shift = cfg.lsb ? bits : 7 - bits;
            tx |= quint8(int(cur.data) << shift);
            rx |= quint8(int(cur.miso) << shift);
            if (++bits == 8) {
                event(cur.t, "SPI", "MOSI 0x" + hx(tx), result.hasMiso ? "MISO 0x" + hx(rx) : QString());
                result.output += char(tx);
                if (result.hasMiso)
                    result.returned += char(rx);
                bits = tx = rx = 0;
            }
        }
        if (bits) {
            ++result.partial;
            event(samples.last().t, "截断", QString::number(bits), "bit");
        }
    } else {
        bool active = false, address = false;
        int bits = 0;
        quint8 byte = 0;
        for (qsizetype i = 1; i < samples.size(); ++i) {
            const auto &cur = samples.at(i);
            const auto &prev = samples.at(i - 1);
            if (prev.clk && cur.clk && prev.data != cur.data) {
                // 停止或重复起始前也会拉高 SCL，此时多采到的一位不计为截断帧。
                if (active && bits > 1) {
                    event(cur.t, "截断", QString::number(bits), "bit");
                    ++result.partial;
                }
                if (!cur.data) {
                    event(cur.t, active ? "重复起始" : "起始");
                    address = active = true;
                } else {
                    if (active)
                        event(cur.t, "停止");
                    active = false;
                }
                bits = byte = 0;
            } else if (active && !prev.clk && cur.clk) {
                if (bits < 8) {
                    byte = quint8((byte << 1) | cur.data);
                    ++bits;
                } else {
                    const auto ack = cur.data ? "NACK" : "ACK";
                    if (cur.data)
                        ++result.nacks;
                    if (address)
                        event(cur.t, byte & 1 ? "地址 · 读" : "地址 · 写", "0x" + hx(byte >> 1), ack);
                    else {
                        event(cur.t, "数据", "0x" + hx(byte), ack);
                        result.output += char(byte);
                    }
                    bits = byte = 0;
                    address = false;
                }
            }
        }
        if (active) {
            event(samples.last().t, "未见停止条件");
            ++result.partial;
        }
    }
    return {};
}

QByteArray exampleCsv(const LogicOptions &cfg) {
    QByteArray data = cfg.spi ? "Time(us),SCK,MOSI,MISO,CS\n" : "Time(us),SCL,SDA\n";
    int t = 0;
    auto sample = [&](int clock, int wire, int other = 0, bool selected = true) {
        data += QByteArray::number(t++) + "," + QByteArray::number(clock) + "," + QByteArray::number(wire);
        if (cfg.spi)
            data += "," + QByteArray::number(other) + "," + QByteArray::number(selected == cfg.highCs);
        data += "\n";
    };
    if (cfg.spi) {
        int idle = cfg.mode >= 2;
        sample(idle, 0, 0, false);
        sample(idle, 0);
        for (int b = 0; b < 16; ++b) {
            int k = cfg.lsb ? 8 * (1 - b / 8) + b % 8 : 15 - b;
            int a = (0x9f00 >> k) & 1, m = (0x00ef >> k) & 1;
            sample(idle, a, m);
            sample(!idle, a, m);
            sample(idle, a, m);
        }
        sample(idle, 0, 0, false);
    } else {
        sample(1, 1);
        sample(1, 0);
        for (int byte : {0x90, 0x1c, 0x0a})
            for (int j = 7; j >= -1; --j) {
                int bit = j >= 0 ? (byte >> j) & 1 : 0;
                sample(0, bit);
                sample(1, bit);
                sample(0, bit);
            }
        sample(0, 0);
        sample(1, 0);
        sample(1, 1);
    }
    return data;
}
class WirePreview final : public QWidget, public WebCanvas::Source {
public:
    QVector<WireState> samples;
    QStringList labels;
    int start = 0;
    WirePreview() {
        setProperty("webCanvas", "logic");
        setMinimumSize(320, 115);
    }
    QJsonObject plotData() const override {
        QJsonArray rows;
        for (int i = start; i < samples.size() && i < start + 97; ++i) {
            const auto &v = samples[i];
            QJsonArray row{v.t};
            for (int lane = 0; lane < labels.size(); ++lane)
                row.append(lane == 0                ? v.clk
                           : lane == 1              ? v.data
                           : labels[lane] == "MISO" ? v.miso
                                                    : v.select);
            rows.append(row);
        }
        return {{"rows", rows}, {"lanes", QJsonArray::fromStringList(labels)}};
    }
};
class LogicPage final : public QWidget {
    QComboBox *protocol = choices({"I²C · 7 位地址", "SPI · 8 位数据"});
    QComboBox *mode = choices({"模式 0", "模式 1", "模式 2", "模式 3"});
    QCheckBox *lsb = new QCheckBox("LSB 优先"), *high = new QCheckBox("高有效 CS");
    QSpinBox *columns[5] = {};
    QLabel *names[5] = {};
    QLabel *status = hint("");
    QPlainTextEdit *report = terminal();
    WirePreview *preview = new WirePreview;
    QSlider *position = new QSlider(Qt::Horizontal);
    QByteArray file;
    QString origin;
    BusResult result;
    LogicOptions options() const {
        LogicOptions cfg;
        cfg.spi = protocol->currentIndex();
        cfg.mode = mode->currentIndex();
        cfg.lsb = lsb->isChecked();
        cfg.highCs = high->isChecked();
        for (int i = 0; i < 5; ++i)
            cfg.columns[i] = columns[i]->value();
        return cfg;
    }
    void decode() {
        auto config = options();
        QString error = decodeLogic(file, config, result);
        report->clear();
        preview->samples.clear();
        if (!error.isEmpty()) {
            result = {};
            status->setText(error);
            return;
        }
        preview->labels = config.spi ? QStringList{"SCK", "MOSI"} : QStringList{"SCL", "SDA"};
        if (config.spi && config.columns[3])
            preview->labels << "MISO";
        if (config.spi && config.columns[4])
            preview->labels << "CS";
        preview->samples = result.samples;
        position->setRange(0, qMax(0, int(preview->samples.size()) - 97));
        position->setValue(0);
        position->setVisible(position->maximum() > 0);
        status->setText(QString("%1   ·   %2 个采样点   ·   %3 字节   ·   %4 处截断%5")
                            .arg(origin)
                            .arg(result.samples.size())
                            .arg(result.output.size())
                            .arg(result.partial)
                            .arg(config.spi ? "" : QString("   ·   NACK %1 次").arg(result.nacks)));
        auto lines = result.events.mid(0, 1000);
        if (result.events.size() > 1000)
            lines << "预览前 1000 条，请导出完整列表。";
        if (lines.isEmpty())
            lines << "未解出完整事件，请检查协议、采样边沿与信号列。";
        report->setPlainText(lines.join('\n').replace(",", "     "));
    }
    void example() {
        for (int i = 0; i < 5; ++i)
            columns[i]->setValue(i + 1);
        file = exampleCsv(options());
        origin = "示例采样 (µs)";
        decode();
    }

public:
    LogicPage() {
        auto *box = new QVBoxLayout(this);
        auto *open = action("导入 CSV", [this] {
            auto path =
                QFileDialog::getOpenFileName(window(), "数字采样", {}, "采样记录 (*.csv *.tsv *.txt)");
            if (path.isEmpty())
                return;
            QFile raw(path);
            if (!raw.open(QIODevice::ReadOnly) || raw.size() > 32 * 1024 * 1024) {
                warn(this, "无法打开或超过 32 MiB。");
                return;
            }
            file = raw.readAll();
            origin = QFileInfo(path).fileName();
            decode();
        });
        auto *exportBtn = action("导出列表", [this] {
            if (result.events.isEmpty()) {
                warn(this, "暂无可导出事件。");
                return;
            }
            auto path =
                QFileDialog::getSaveFileName(window(), "导出解码结果", "logic.csv", "解码结果 (*.csv)");
            writeFile(this, path,
                      "\xEF\xBB\xBF" + QString("时间,事件,数据,详情\n").toUtf8() +
                          result.events.join('\n').toUtf8());
        });
        box->addLayout(
            line({protocol, mode, lsb, high, open, action("示例", [this] { example(); }), exportBtn}, true));
        auto *row = new QHBoxLayout;
        QStringList labels = {"时间", "SCL", "SDA", "MISO", "CS"};
        for (int i = 0; i < 5; ++i) {
            names[i] = new QLabel(labels[i]);
            columns[i] = integer(i < 3 ? 1 : 0, 128, i + 1);
            row->addWidget(names[i]);
            row->addWidget(columns[i]);
        }
        row->addWidget(action("重新解码", [this] { decode(); }));
        box->addLayout(row);
        box->addWidget(hint("按列号选择时间与数字信号。首列为 1，MISO 或 CS 设为 0 "
                            "可省略。每行一个采样点，时间递增，信号值为 0 或 1。"));
        box->addWidget(preview, 1);
        box->addWidget(position);
        box->addWidget(status);
        box->addWidget(report, 1);
        auto change = [this] {
            bool spi = protocol->currentIndex();
            mode->setVisible(spi);
            lsb->setVisible(spi);
            high->setVisible(spi);
            names[1]->setText(spi ? "SCK" : "SCL");
            names[2]->setText(spi ? "MOSI" : "SDA");
            for (int k : {3, 4}) {
                names[k]->setVisible(spi);
                columns[k]->setVisible(spi);
            }
            if (file.isEmpty() || origin == "示例采样 (µs)")
                example();
            else
                decode();
        };
        connect(protocol, &QComboBox::currentIndexChanged, this, change);
        connect(position, &QSlider::valueChanged, this, [this](int n) { preview->start = n; });
        connect(mode, &QComboBox::currentIndexChanged, this, &LogicPage::decode);
        for (auto *button : {lsb, high})
            connect(button, &QCheckBox::toggled, this, &LogicPage::decode);
        change();
    }
};

QWidget *makeLogicPage() {
    return new LogicPage;
}

bool testLogic(QString *error) {
    auto fail = [&](QString message) {
        if (error)
            *error = message;
        return false;
    };
    BusResult result;
    LogicOptions cfg;
    if (!decodeLogic(exampleCsv(cfg), cfg, result).isEmpty() || result.output.toHex() != "1c0a" ||
        result.nacks || result.partial)
        return fail("I2C 解码");
    cfg.spi = true;
    for (cfg.mode = 0; cfg.mode < 4; ++cfg.mode)
        for (bool lsb : {true, false})
            for (bool high : {true, false}) {
                cfg.lsb = lsb;
                cfg.highCs = high;
                if (!decodeLogic(exampleCsv(cfg), cfg, result).isEmpty() || result.output.toHex() != "9f00" ||
                    result.returned.toHex() != "00ef" || result.partial)
                    return fail("SPI 解码");
            }
    return true;
}

} // namespace wt::tools_private
