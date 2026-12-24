#include "common_p.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QTabWidget>
#include <QTextStream>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <tuple>

namespace wt::tools_private {

// 读取浮点数时先还原位模式，再通过 memcpy 转换，避免未对齐访问。
template <typename Float> QString realText(const QByteArray &littleEndian) {
    Float f;
    auto bitPattern = sizeof(f) == 4 ? quint64(qFromLittleEndian<quint32>(littleEndian.constData()))
                                     : qFromLittleEndian<quint64>(littleEndian.constData());
    if constexpr (sizeof(f) == 4) {
        quint32 bits = quint32(bitPattern);
        std::memcpy(&f, &bits, 4);
    } else
        std::memcpy(&f, &bitPattern, 8);
    return QString::number(f, 'g', std::numeric_limits<Float>::max_digits10);
}
class BytePage final : public QWidget {
    ToolsPanel *owner;
    QComboBox *mode =
        choices({"HEX / C 数组", "十进制字节", "二进制字节", "UTF-8 文本", "float32", "float64"});
    QComboBox *endian = choices({"小端 LE", "大端 BE"});
    QPlainTextEdit *source = terminal(false);
    QPlainTextEdit *display = terminal();
    QSpinBox *offset = integer(0, 0, 0);
    QLabel *count = new QLabel;
    QCheckBox *bits[8]{};
    QByteArray data;

public:
    explicit BytePage(ToolsPanel *parent) : owner(parent) {
        auto *box = new QVBoxLayout(this);
        box->addLayout(line({new QLabel("输入格式"), mode, new QLabel("字节序"), endian, count}, true));
        source->setMaximumHeight(94);
        source->setPlaceholderText("输入 HEX、C 数组或其他类型的数据");
        box->addWidget(source);
        auto *row = line({new QLabel("字节偏移"), offset});
        for (int i = 7; i >= 0; --i) {
            bits[i] = new QCheckBox("b" + QString::number(i));
            row->addWidget(bits[i]);
            connect(bits[i], &QCheckBox::clicked, this, [this, i] {
                const int j = offset->value();
                if (j >= data.size())
                    return;
                data[j] = char(data[j] ^ (1 << i));
                replace(data);
            });
        }
        row->addStretch();
        box->addLayout(row);
        box->addWidget(display, 1);
        box->addLayout(line(
            {action("复制 HEX", [this] { QApplication::clipboard()->setText(data.toHex(' ').toUpper()); }),
             action("复制 C 数组", [this] { QApplication::clipboard()->setText(formatted(data, 0)); }),
             action("另存 BIN",
                    [this] {
                        if (!data.isEmpty())
                            writeFile(this, QFileDialog::getSaveFileName(window(), "导出", "data.bin"), data);
                    }),
             action("填入发送区",
                    [this] {
                        if (!data.isEmpty())
                            emit owner->prepareSend(data);
                    })},
            true));
        connect(source, &QPlainTextEdit::textChanged, this, &BytePage::decode);
        connect(mode, &QComboBox::currentIndexChanged, this, &BytePage::decode);
        connect(endian, &QComboBox::currentIndexChanged, this, &BytePage::decode);
        connect(offset, &QSpinBox::valueChanged, this, &BytePage::refresh);
        replace(QByteArray::fromHex("DC0A00000000803F"));
    }
    void replace(QByteArray bytes) {
        QSignalBlocker guard(mode);
        mode->setCurrentIndex(0);
        source->setPlainText(bytes.toHex(' ').toUpper());
    }

private:
    void decode() {
        const QString s = source->toPlainText();
        data.clear();
        if (s.size() <= 1024 * 1024) {
            int m = mode->currentIndex();
            if (m < 3)
                data = parseBytes(s, m == 0 ? 16 : m == 1 ? 10 : 2);
            else if (m == 3)
                data = s.toUtf8();
            else {
                bool ok = false;
                if (m == 4) {
                    float n = s.toFloat(&ok);
                    quint32 u;
                    std::memcpy(&u, &n, 4);
                    data.resize(4);
                    qToLittleEndian(u, data.data());
                } else {
                    double n = s.toDouble(&ok);
                    quint64 u;
                    std::memcpy(&u, &n, 8);
                    data.resize(8);
                    qToLittleEndian(u, data.data());
                }
                if (!ok)
                    data.clear();
                if (endian->currentIndex())
                    std::reverse(data.begin(), data.end());
            }
        }
        offset->setMaximum(qMax(0, int(data.size()) - 1));
        refresh();
    }
    void refresh() {
        count->setText(QString("%1 B").arg(data.size()));
        const int j = offset->value();
        for (int i = 0; i < 8; ++i) {
            bits[i]->setEnabled(!data.isEmpty());
            bits[i]->setChecked(!data.isEmpty() && (data[j] & (1 << i)));
        }
        if (data.isEmpty()) {
            display->setPlainText("请输入有效数据，文本长度限制为 1 Mi 字符。");
            return;
        }
        QString out;
        QTextStream os(&out);
        QByteArray view = data.mid(j, 128);
        os << "偏移  0x" << hx(j, 4) << "    " << (data.size() - j > 128 ? "预览前 128 B" : "") << "\nHEX   "
           << view.toHex(' ').toUpper() << "\nDEC   ";
        for (auto c : view)
            os << int(quint8(c)) << ' ';
        os << "\nBIN   ";
        for (auto c : view)
            os << QString::number(quint8(c), 2).rightJustified(8, '0') << ' ';
        os << "\nASCII ";
        for (auto c : view)
            os << QChar::fromLatin1(c >= 32 && c < 127 ? c : '.');
        if (view.isValidUtf8()) {
            auto decoded = QString::fromUtf8(view);
            decoded.replace('\n', "\\n").replace('\r', "\\r").replace('\t', "\\t").replace(QChar(0), "\\0");
            os << "\nUTF8  " << decoded;
        } else
            os << "\nUTF8  非完整 UTF-8 文本";
        os << "\n\n";
        for (int n : {1, 2, 4, 8}) {
            if (n > view.size())
                break;
            QByteArray chunk = view.left(n);
            if (endian->currentIndex())
                std::reverse(chunk.begin(), chunk.end());
            quint64 value = 0;
            for (int k = n - 1; k >= 0; --k)
                value = (value << 8) | quint8(chunk[k]);
            qint64 signedValue = qint64(value);
            if (n < 8 && (value >> (8 * n - 1)))
                signedValue -= qint64(1) << (8 * n);
            os << "uint" << n * 8 << " = " << value << "      int" << n * 8 << " = " << signedValue;
            if (n == 4)
                os << "      float32 = " << realText<float>(chunk);
            if (n == 8)
                os << "      float64 = " << realText<double>(chunk);
            os << "\n";
        }
        display->setPlainText(out);
    }
};

struct TimerResult {
    int div = 1, period = 1;
    double actual = 0;
};
TimerResult timerValues(double clock, double wanted) {
    TimerResult best{};
    double bestError = std::numeric_limits<double>::infinity();
    for (int div = 1; div <= 65536; ++div) {
        double ratio = clock / (wanted * div);
        int p = int(qBound(1.0, ratio, 65536.0));
        for (int n : {p, qMin(65536, p + 1)}) {
            double actual = clock / (div * double(n));
            double err = std::abs(actual - wanted);
            if (err < bestError) {
                best = {div, n, actual};
                bestError = err;
            }
        }
        if (bestError == 0 || ratio < 1)
            break;
    }
    return best;
}
class CalcPage final : public QWidget {
    using Formula = std::function<QString(const QVector<double> &)>;
    using Field = std::tuple<QString, double, double, double, int>;
    QTabWidget *tabs = new QTabWidget;
    void sheet(QString title, QString note, std::initializer_list<Field> params, Formula calculate) {
        auto *panel = new QWidget;
        auto *box = new QVBoxLayout(panel);
        auto *grid = new QFormLayout;
        QVector<QDoubleSpinBox *> values;
        for (const auto &[label, initial, min, max, places] : params) {
            auto *edit = new QDoubleSpinBox;
            edit->setDecimals(places);
            edit->setRange(min, max);
            edit->setValue(initial);
            edit->setKeyboardTracking(false);
            grid->addRow(label, edit);
            values << edit;
        }
        auto *result = terminal();
        result->setMaximumHeight(132);
        auto update = [=] {
            QVector<double> numbers;
            for (auto *s : values)
                numbers << s->value();
            result->setPlainText(calculate(numbers));
        };
        for (auto *v : values)
            connect(v, &QDoubleSpinBox::valueChanged, panel, update);
        box->addWidget(hint(note));
        box->addLayout(grid);
        box->addWidget(result, 1);
        box->addLayout(line(
            {action("复制计算结果", [result] { QApplication::clipboard()->setText(result->toPlainText()); })},
            true));
        box->addStretch();
        tabs->addTab(panel, title);
        update();
    }

public:
    CalcPage() {
        (new QVBoxLayout(this))->addWidget(tabs);
        sheet("PWM / 定时器", "边沿对齐、向上计数、16 位 PSC 和 ARR。搜索频率误差最小的组合。",
              {{"定时器时钟 (MHz)", 72, 0.001, 2000, 6},
               {"目标频率 (Hz)", 1000, 0.000001, 2e9, 6},
               {"占空比 (%)", 50, 0, 100, 3}},
              [](auto v) {
                  auto p = timerValues(v[0] * 1e6, v[1]);
                  int c = qRound(p.period * v[2] / 100);
                  return QString("PSC = %1    ARR = %2    CCR = %3\n实际频率 %4 Hz    误差 %5 ppm\n占空比 %6 "
                                 "%   周期 %7 µs%8")
                      .arg(p.div - 1)
                      .arg(p.period - 1)
                      .arg(c)
                      .arg(describe(p.actual))
                      .arg(describe((p.actual / v[1] - 1) * 1e6))
                      .arg(describe(c * 100. / p.period))
                      .arg(describe(1e6 / p.actual))
                      .arg(c == 65536 ? "\nCCR 溢出，100% 请使用强制有效模式。" : "");
              });
        sheet("UART", "通用整数分频 UART。带小数分频的器件请按手册核对。",
              {{"外设时钟 (MHz)", 48, 0.001, 2000, 6},
               {"目标波特率", 115200, 1, 2e9, 0},
               {"过采样倍数", 16, 1, 256, 0}},
              [](auto v) {
                  double div = qMax(1., std::round(v[0] * 1e6 / (v[1] * v[2]))),
                         baud = v[0] * 1e6 / (div * v[2]);
                  return QString("分频系数 %1    实际波特率 %2 bps\n误差 %3 %    位时间 %4 µs")
                      .arg(describe(div), describe(baud), describe((baud / v[1] - 1) * 100),
                           describe(1e6 / baud));
              });
        sheet("ADC", "理想单端 ADC，使用端点映射 V = code × Vref / (2ⁿ − 1)。",
              {{"分辨率 (bit)", 12, 1, 32, 0},
               {"参考电压 (V)", 3.3, 0.000001, 1000, 6},
               {"数字码值", 2048, 0, 4294967295., 0},
               {"输入电压 (V)", 1.65, 0, 1000, 6}},
              [](auto v) {
                  double full = std::exp2(v[0]) - 1;
                  return QString("满量程 %1    标称 LSB %2 mV\n码值 → 电压    %3\n电压 → 码值    %4")
                      .arg(describe(full), describe(v[1] / (full + 1) * 1000),
                           v[2] <= full ? describe(v[2] * v[1] / full) + " V" : "码值超限",
                           v[3] <= v[1] ? describe(std::round(v[3] * full / v[1])) : "超出参考电压");
              });
        sheet("分压 / 上拉", "两电阻空载分压。开漏上拉按 30% 至 70% 上升时间和灌电流估算。",
              {{"电源 (V)", 3.3, 0.01, 100, 4},
               {"上臂 (kΩ)", 10, 0.001, 1e6, 3},
               {"下臂 (kΩ)", 20, 0.001, 1e6, 3},
               {"总线电容 (pF)", 100, 0.01, 1e6, 2},
               {"上升时间 (ns)", 300, 0.01, 1e6, 2},
               {"允许灌电流 (mA)", 3, 0.001, 1000, 3},
               {"低电平 (V)", 0.4, 0, 100, 3}},
              [](auto v) {
                  double low = (v[0] - v[6]) / v[5], high = v[4] / (0.8473 * v[3]);
                  return QString("分压 %1 V    静态电流 %2 mA\n上拉范围 %3")
                      .arg(describe(v[0] * v[2] / (v[1] + v[2])), describe(v[0] / (v[1] + v[2])),
                           low <= 0 || low > high ? "输入条件无解"
                                                  : describe(low) + " ～ " + describe(high) + " kΩ");
              });
        sheet("RGB565", "输入 RGB888，按 R5 G6 B5 位序组合。",
              {{"红色 R", 47, 0, 255, 0}, {"绿色 G", 102, 0, 255, 0}, {"蓝色 B", 220, 0, 255, 0}},
              [](auto v) {
                  quint16 p = rgb565(qRgb(int(v[0]), int(v[1]), int(v[2])));
                  return QString("RGB565  0x%1    %2\n大端 %3 %4    小端 %4 %3")
                      .arg(hx(p, 4), QString::number(p, 2).rightJustified(16, '0'), hx(p >> 8), hx(p & 255));
              });
    }
};

QWidget *makeBytePage(ToolsPanel *owner, std::function<void(const QByteArray &)> &replace) {
    auto *view = new BytePage(owner);
    replace = [view](const QByteArray &data) { view->replace(data); };
    return view;
}

QWidget *makeCalcPage() {
    return new CalcPage;
}

bool testBytes(QString *error) {
    auto fail = [&](QString message) {
        if (error)
            *error = message;
        return false;
    };
    const auto raw = QByteArray::fromHex("8161ce13b434862f4c2ced461e678ad79396cb2cff1c3fc7743db858cc702352");
    for (int i = 0; i <= 4; ++i)
        if (parseBytes(formatted(raw, i), i == 4 ? 10 : 16) != raw)
            return fail("取模代码往返");
    if (!parseBytes("AA 1 2").isEmpty() || parseBytes("DB 80") != QByteArray::fromHex("DB80"))
        return fail("字节解析");
    auto p = timerValues(72000000, 1000);
    if (p.actual != 1000 || p.period != 36000 || p.div != 2 || rgb565(qRgb(255, 0, 0)) != 0xf800)
        return fail("定时器 / RGB");
    return true;
}

} // namespace wt::tools_private
