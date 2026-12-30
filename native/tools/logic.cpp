#include "common_p.h"
#include "web/canvas_model.h"
#include <QCheckBox>
#include <QSet>
#include <QSlider>
#include <cmath>
#include <algorithm>
#include <optional>
#include <QJsonArray>
#include <QJsonObject>

namespace wt::tools_private {

// 数字采样保留文件时基，按时钟沿解码。列号从 1 开始，0 表示可选信号缺失。
struct WireState {
    double t = 0;
    bool clk = false, data = false, miso = false, select = false;
};
struct LogicOptions {
    bool spi = false, lsb = false, highCs = false;
    int mode = 0, wordBits = 8;
    bool uart = false, invert = false;
    int baud = 115200, bits = 8, parity = 0, stops = 1;
    double ticksPerSecond = 1;
    int columns[5] = {1, 2, 3, 4, 5}; // 时间、SCK/SCL、MOSI/SDA、MISO、CS
};
struct BusResult {
    QVector<WireState> samples;
    QStringList events;
    QByteArray output, returned;
    int nacks = 0, partial = 0, badParity = 0, badStop = 0;
    QVector<double> faults;
    bool hasMiso = false;
};

QString decodeLogic(const QByteArray &file, const LogicOptions &cfg, BusResult &result) {
    result = {};
    int lineNo = 0;
    QSet<int> used;
    for (int i = 0; i < (cfg.uart ? 2 : cfg.spi ? 5 : 3); ++i) {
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
        for (int c = 1; c < (cfg.uart ? 2 : cfg.spi ? 5 : 3); ++c) {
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
        if (name == "截断" || name == "地址错误" || name == "未见停止条件" ||
            note.contains("错误")) result.faults.push_back(t);
        result.events << QString::number(t, 'g', 16) + "," + name + "," + data + "," + note;
    };
    if (cfg.uart) {
        // A CSV can contain evenly spaced samples or only transitions. Sample at bit centres.
        const double bit = cfg.ticksPerSecond / cfg.baud;
        auto high = [&](qsizetype i) { return samples[i].clk != cfg.invert; };
        double ready = samples.first().t;
        for (qsizetype i = 1; i < samples.size(); ++i) {
            const double t = samples[i].t;
            if (t < ready || !high(i-1) || high(i)) continue;
            qsizetype j = i;
            auto at = [&](double offset) {
                const double target = t + offset * bit;
                while (j+1 < samples.size() && samples[j+1].t <= target) ++j;
                return high(j);
            };
            if (at(.5)) continue;
            const int stopAt = 1 + cfg.bits + int(cfg.parity != 0);
            if (samples.last().t < t + (stopAt + cfg.stops - .5) * bit) {
                ++result.partial;
                event(t, "截断", {}, "UART 帧不完整");
                break;
            }
            int ones = 0, data = 0;
            for (int k = 0; k < cfg.bits; ++k)
                if (at(1.5+k)) { data |= 1 << k; ++ones; }
            QStringList problems;
            if (cfg.parity && at(1.5+cfg.bits) != bool((ones & 1) ^ int(cfg.parity == 2))) {
                ++result.badParity;
                problems << "校验错误";
            }
            if (!at(stopAt+.5) || (cfg.stops == 2 && !at(stopAt+1.5))) {
                ++result.badStop;
                problems << "停止位错误";
            }
            if (problems.isEmpty()) result.output += char(data);
            event(t, "UART", "0x"+hx(data), problems.isEmpty() ? QString("正常") : problems.join(" / "));
            ready = t + (stopAt + cfg.stops - .5) * bit;
        }
    } else if (cfg.spi) {
        bool rising = (cfg.mode == 0 || cfg.mode == 3);
        int bits = 0;
        quint16 tx = 0, rx = 0;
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
            int shift = cfg.lsb ? bits : cfg.wordBits - 1 - bits;
            tx |= quint16(int(cur.data) << shift);
            rx |= quint16(int(cur.miso) << shift);
            if (++bits == cfg.wordBits) {
                event(cur.t, "SPI", "MOSI 0x" + hx(tx, bits / 4),
                      result.hasMiso ? "MISO 0x" + hx(rx, bits / 4) : QString());
                if (bits == 16) {
                    result.output += char(tx >> 8);
                    if (result.hasMiso) result.returned += char(rx >> 8);
                }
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
        bool active = false, address = false, reading = false;
        std::optional<double> readNack;
        int tenPrefix = -1, tenAddress = -1;
        int bits = 0;
        quint8 byte = 0;
        for (qsizetype i = 1; i < samples.size(); ++i) {
            const auto &cur = samples.at(i);
            const auto &prev = samples.at(i - 1);
            if (prev.clk && cur.clk && prev.data != cur.data) {
                // 读操作中最后一个数据字节的 NACK 可由停止或重复起始正常结束。
                readNack.reset();
                reading = false;
                // 停止或重复起始前也会拉高 SCL，此时多采到的一位不计为截断帧。
                if (active && bits > 1) {
                    event(cur.t, "截断", QString::number(bits), "bit");
                    ++result.partial;
                }
                if (tenPrefix >= 0) {
                    event(cur.t, "地址错误", {}, "十位地址缺少低字节");
                    ++result.partial;
                    tenPrefix = -1;
                }
                if (cur.data || !active) tenAddress = -1;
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
                if (readNack && bits == 1) {
                    // 主机 NACK 后仍继续时钟传输，记在原 NACK 位置。
                    result.faults.push_back(*readNack);
                    readNack.reset();
                }
                if (bits < 8) {
                    byte = quint8((byte << 1) | cur.data);
                    ++bits;
                } else {
                    const auto ack = cur.data ? "NACK" : "ACK";
                    if (cur.data) {
                        ++result.nacks;
                        if (!address && reading)
                            readNack = cur.t;
                        else
                            result.faults.push_back(cur.t);
                    }
                    if (address && (byte & 0xf8) == 0xf0) {
                        const int prefix = (byte & 6) << 7;
                        if (!(byte & 1)) {
                            tenAddress = -1;
                            tenPrefix = cur.data ? -1 : prefix;
                            event(cur.t, "十位地址前缀", "0x" + hx(byte), ack);
                        } else if (tenAddress >= 0 && (tenAddress & 0x300) == prefix) {
                            reading = !cur.data;
                            event(cur.t, "十位地址 · 读", "0x" + hx(tenAddress, 3), ack);
                        } else {
                            ++result.partial;
                            event(cur.t, "地址错误", "0x" + hx(byte), "未找到对应的十位写地址");
                        }
                    } else if (tenPrefix >= 0) {
                        tenAddress = tenPrefix | byte;
                        tenPrefix = -1;
                        event(cur.t, "十位地址 · 写", "0x" + hx(tenAddress, 3), ack);
                        if (cur.data)
                            tenAddress = -1;
                    } else if (address) {
                        tenAddress = -1;
                        reading = (byte & 1) && !cur.data;
                        event(cur.t, byte & 1 ? "地址 · 读" : "地址 · 写", "0x" + hx(byte >> 1), ack);
                    } else {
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

// The CLI accepts inline samples only and never opens paths supplied by the caller.
QJsonObject decodeLogicRequest(const QJsonObject &request) {
    auto fail = [](const QString &reason) { return QJsonObject{{"ok",false},{"error",reason}}; };
    const auto proto = request["protocol"].toString().toLower();
    if (proto != "i2c" && proto != "spi" && proto != "uart") return fail("protocol 须为 i2c、spi 或 uart");
    LogicOptions cfg;
    cfg.spi = proto == "spi";
    cfg.uart = proto == "uart";
    const auto csv = request["csv"].toString().toUtf8();
    if (csv.isEmpty() || csv.size() > 512 * 1024) return fail("请提供不超过 512 KiB 的 CSV 内容");
    auto integerOr = [&](const char *name,int fallback) {
        return request.contains(name) ? request[name].toInt(-1) : fallback;
    };
    for (auto key : {"parity", "unit"})
        if (request.contains(key) && !request[key].isString()) return fail("parity 和 unit 须为字符串");
    cfg.bits = integerOr("bits",8);
    cfg.baud = integerOr("baud",115200);
    cfg.stops = integerOr("stops",1);
    cfg.parity = QStringList{"N","E","O"}.indexOf(request["parity"].toString("N").toUpper());
    cfg.mode = integerOr("mode",0);
    cfg.wordBits = integerOr("wordBits",8);
    if (cfg.mode < 0 || cfg.mode > 3 || (cfg.wordBits != 8 && cfg.wordBits != 16) ||
        cfg.baud < 1 || cfg.baud > 10000000 || cfg.bits < 5 || cfg.bits > 8 ||
        cfg.parity < 0 || (cfg.stops != 1 && cfg.stops != 2)) return fail("协议参数无效");
    for (auto key : {"invert","lsb","highCs"})
        if (request.contains(key) && !request[key].isBool()) return fail("极性与位序选项须为布尔值");
    cfg.invert = request["invert"].toBool();
    cfg.lsb = request["lsb"].toBool();
    cfg.highCs = request["highCs"].toBool();
    const int scale = QStringList{"s","ms","us","ns"}.indexOf(request["unit"].toString("s"));
    if (scale < 0) return fail("unit 须为 s、ms、us 或 ns");
    cfg.ticksPerSecond = std::pow(1000.,scale);
    if (request.contains("columns")) {
        const auto cols = request["columns"].toArray();
        if (cols.size() != (cfg.spi ? 5 : cfg.uart ? 2 : 3)) return fail("列号数目不匹配");
        for (int i=0; i<cols.size(); ++i) {
            cfg.columns[i] = cols[i].toInt(-1);
            if (cfg.columns[i] < 0 || cfg.columns[i] > 128) return fail("请检查列号");
        }
    }
    BusResult result;
    auto err = decodeLogic(csv,cfg,result);
    if (!err.isEmpty()) return fail(err);
    return {{"ok",true},{"protocol",proto},{"sampleCount",result.samples.size()},
            {"eventCount",result.events.size()},{"faults",result.faults.size()},
            {"partial",result.partial},{"nacks",result.nacks},{"parityErrors",result.badParity},
            {"stopErrors",result.badStop},{"byteCount",result.output.size()},
            {"hex",QString::fromLatin1(result.output.left(32768).toHex())},
            {"miso",QString::fromLatin1(result.returned.left(32768).toHex())},
            {"events",QJsonArray::fromStringList(result.events.mid(0,1000))},
            {"truncated",result.events.size()>1000 || result.output.size()>32768}};
}

class WirePreview final : public QWidget, public WebCanvas::Source {
public:
    QVector<WireState> samples;
    QStringList labels;
    int start = 0, span = 96;
    int revision = 0;
    double units = 1;
    WirePreview() {
        setProperty("webCanvas", "logic");
        setMinimumSize(320, 115);
    }
    QJsonObject plotData() const override {
        QJsonArray rows;
        for (int i = start; i < samples.size() && i <= start + span; ++i) {
            const auto &v = samples[i];
            QJsonArray row{v.t};
            for (int lane = 0; lane < labels.size(); ++lane)
                row.append(lane == 0                ? v.clk
                           : lane == 1              ? v.data
                           : labels[lane] == "MISO" ? v.miso
                                                    : v.select);
            rows.append(row);
        }
        return {{"rows", rows}, {"lanes", QJsonArray::fromStringList(labels)},
                {"revision",revision},{"units",units}};
    }
};
class LogicPage final : public QWidget {
    QComboBox *protocol = choices({"I²C · 7 / 10 位", "SPI", "UART"});
    QComboBox *width = choices({"8 位数据","16 位数据"});
    QComboBox *scale = choices({"时间 · s","时间 · ms","时间 · µs","时间 · ns"});
    QComboBox *zoom = choices({"32 点","96 点","256 点","512 点","1024 点"});
    QComboBox *dataBits = choices({"8 位","7 位","6 位","5 位"});
    QComboBox *parity = choices({"无校验","偶校验","奇校验"});
    QComboBox *stops = choices({"1 停止位","2 停止位"});
    QSpinBox *baud = integer(1, 10000000, 115200);
    QCheckBox *invert = new QCheckBox("反相");
    QPushButton *nextFault = nullptr;
    int fault = -1;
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
        cfg.spi = protocol->currentIndex() == 1;
        cfg.uart = protocol->currentIndex() == 2;
        cfg.wordBits = width->currentIndex() ? 16 : 8;
        cfg.baud = baud->value();
        cfg.bits = 8 - dataBits->currentIndex();
        cfg.parity = parity->currentIndex();
        cfg.stops = stops->currentIndex()+1;
        cfg.invert = invert->isChecked();
        cfg.ticksPerSecond = std::pow(1000., scale->currentIndex());
        cfg.mode = mode->currentIndex();
        cfg.lsb = lsb->isChecked();
        cfg.highCs = high->isChecked();
        for (int i = 0; i < 5; ++i)
            cfg.columns[i] = columns[i]->value();
        return cfg;
    }
    void range() {
        static constexpr int sizes[]{32,96,256,512,1024};
        preview->span = sizes[qBound(0,zoom->currentIndex(),4)]-1;
        position->setRange(0, qMax(0, int(preview->samples.size()) - preview->span - 1));
        position->setVisible(position->maximum() > 0);
    }
    void decode() {
        fault = -1;
        ++preview->revision;
        nextFault->setEnabled(false);
        nextFault->setText("定位异常");
        position->setValue(0);
        preview->start = 0;
        auto config = options();
        const auto error = file.isEmpty() ? QString("请导入 CSV 采样记录") : decodeLogic(file, config, result);
        report->clear();
        preview->samples.clear();
        if (!error.isEmpty()) {
            result = {};
            preview->labels.clear();
            position->hide();
            status->setText(error);
            return;
        }
        preview->units = config.ticksPerSecond;
        preview->labels = config.uart ? QStringList{"RX"} : config.spi ? QStringList{"SCK", "MOSI"} : QStringList{"SCL", "SDA"};
        if (config.spi && config.columns[3])
            preview->labels << "MISO";
        if (config.spi && config.columns[4])
            preview->labels << "CS";
        preview->samples = result.samples;
        range();
        nextFault->setEnabled(!result.faults.isEmpty());
        nextFault->setText(QString("定位异常 (%1)").arg(result.faults.size()));
        status->setText(QString("%1   ·   %2 个采样点   ·   %3 字节   ·   %4 处截断%5")
                            .arg(origin)
                            .arg(result.samples.size())
                            .arg(result.output.size())
                            .arg(result.partial)
                            .arg(config.uart ? QString("   ·   校验错误 %1   ·   停止位错误 %2")
                                .arg(result.badParity).arg(result.badStop)
                                : config.spi ? "" : QString("   ·   NACK %1 次").arg(result.nacks)));
        auto lines = result.events.mid(0, 1000);
        if (result.events.size() > 1000)
            lines << "预览前 1000 条，请导出完整列表。";
        if (lines.isEmpty())
            lines << "未解出完整事件，请检查协议、采样边沿与信号列。";
        report->setPlainText(lines.join('\n').replace(",", "     "));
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
        zoom->setCurrentIndex(1);
        nextFault = action("定位异常", [this] {
            if (result.faults.isEmpty()) return;
            fault = (fault + 1) % int(result.faults.size());
            const auto t = result.faults.at(fault);
            auto index = std::lower_bound(result.samples.cbegin(),result.samples.cend(),t,
                                         [](const WireState &s,double v){ return s.t < v; });
            position->setValue(int(index-result.samples.cbegin()) - preview->span/2);
            nextFault->setText(QString("异常 %1 / %2").arg(fault+1).arg(result.faults.size()));
            status->setText(QString("异常 %1 / %2   ·   时间 %3   ·   %4")
                            .arg(fault+1).arg(result.faults.size()).arg(t,0,'g',12).arg(origin));
        });
        box->addLayout(line({protocol, scale, zoom, nextFault, open, exportBtn}, true));
        auto *rateLabel = new QLabel("波特率");
        box->addLayout(line({mode,width,lsb,high,rateLabel,baud,dataBits,parity,stops,invert},true));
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
        box->addWidget(hint("列号从 1 起，MISO / CS 设 0 可省略。UART 请核对时间单位。点击波形放置 A、B，拖动微调，双击清除。"));
        box->addWidget(preview, 1);
        box->addWidget(position);
        box->addWidget(status);
        box->addWidget(report, 1);
        auto change = [this,rateLabel] {
            bool spi = protocol->currentIndex() == 1;
            bool uart = protocol->currentIndex() == 2;
            width->setVisible(spi);
            for (QWidget *w : QList<QWidget *>{rateLabel,baud,dataBits,parity,stops,invert}) w->setVisible(uart);
            names[2]->setVisible(!uart);
            columns[2]->setVisible(!uart);
            mode->setVisible(spi);
            lsb->setVisible(spi);
            high->setVisible(spi);
            names[1]->setText(uart ? "RX" : spi ? "SCK" : "SCL");
            names[2]->setText(spi ? "MOSI" : "SDA");
            for (int k : {3, 4}) {
                names[k]->setVisible(spi);
                columns[k]->setVisible(spi);
            }
            decode();
        };
        connect(protocol, &QComboBox::currentIndexChanged, this, change);
        connect(position, &QSlider::valueChanged, this, [this](int n) { preview->start = n; });
        connect(zoom, &QComboBox::currentIndexChanged, this, &LogicPage::range);
        baud->setKeyboardTracking(false);
        connect(baud, &QSpinBox::valueChanged, this, &LogicPage::decode);
        for (auto *cb : {mode,width,scale,dataBits,parity,stops})
            connect(cb, &QComboBox::currentIndexChanged, this, &LogicPage::decode);
        for (auto *button : {lsb, high, invert})
            connect(button, &QCheckBox::toggled, this, &LogicPage::decode);
        change();
    }
};

QWidget *makeLogicPage() {
    return new LogicPage;
}

} // namespace wt::tools_private
