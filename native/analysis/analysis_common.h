#pragma once

#include <QColor>
#include <QMap>
#include <QStringList>
#include <QWidget>
#include <array>
#include <deque>
#include <functional>
#include <limits>

class QBoxLayout;
class QDialog;
class QDoubleSpinBox;
class QFormLayout;
class QPushButton;
class QPainter;

namespace wavetrace::analysis {
constexpr double pi = 3.14159265358979323846;
constexpr double missing = std::numeric_limits<double>::quiet_NaN();
constexpr int maxChannels = 16;
inline const QColor canvas("#101a2c"), grid("#283951"), ink("#e6f0ff"), dim("#9fb4cf");

QColor color(int index);
QString number(double v, int digits = 6);
QString shorten(const QPainter &p, const QString &s, int width);
QDoubleSpinBox *decimal(double value, double lo = -1e12, double hi = 1e12, int digits = 5);
bool acceptDialog(QDialog &box, QFormLayout *form);
QPushButton *button(QBoxLayout *layout, const QString &text, std::function<void()> fn);
void saveCsv(QWidget *parent, const QString &name, const QByteArray &data);
QByteArray csvName(QString text);

// 一帧对应一个样本。未出现的通道用 NaN 标记，不能沿用上一帧的值。
struct Sample {
    qint64 ms;
    quint64 id;
    std::array<double, maxChannels> v;
};
using Samples = std::deque<Sample>;

struct History {
    QStringList names;
    Samples samples;
    bool append(qint64 ms, quint64 id, const QMap<QString, double> &input);
    Samples::const_iterator beginAt(double start) const;
};

// 统计只考虑当前时间窗口内的有限值。
struct Stats {
    int n = 0;
    double lo = missing, hi = missing, mean = 0, last = missing;
    void add(double x);
};

// 同一通道跨越中点的完整周期。时间不可靠时保留峰峰值，时域读数置空。
struct PulseMetrics {
    double frequencyHz = missing, periodMs = missing, dutyPercent = missing;
    int cycles = 0;
    QString hint;
};
PulseMetrics measurePulse(const History &history, int channel, double start, double stop, const Stats &stats);

enum TriggerMode { Disabled, Below, Above, Rising, Falling, Either };
struct TriggerDetector {
    int side = 0;
    int feed(int mode, double value, double level, double hysteresis);
};

} // namespace wavetrace::analysis
