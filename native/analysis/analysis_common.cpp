#include "analysis_common.h"
#include "web/web_dialog.h"

#include <QBoxLayout>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <utility>

namespace wavetrace::analysis {
const QColor colors[] = {QColor("#56dfc2"), QColor("#70adff"), QColor("#ffc574"), QColor("#e696fd"),
                         QColor("#ff8b98"), QColor("#a1df72"), QColor("#63d7ff"), QColor("#c3afff"),
                         QColor("#ffd7ea"), QColor("#fed75e"), QColor("#80f4f4"), QColor("#ffa688"),
                         QColor("#dadbff"), QColor("#b5f6b2"), QColor("#e3ed7c"), QColor("#fafafa")};
QColor color(int index) {
    return colors[index % 16];
}
QString number(double v, int digits) {
    return std::isfinite(v) ? QString::number(v, 'g', digits) : QStringLiteral("—");
}
QString shorten(const QPainter &p, const QString &s, int width) {
    return p.fontMetrics().elidedText(s, Qt::ElideMiddle, qMax(1, width));
}
QDoubleSpinBox *decimal(double value, double lo, double hi, int digits) {
    auto *s = new QDoubleSpinBox;
    s->setDecimals(digits);
    s->setRange(lo, hi);
    s->setValue(value);
    s->setKeyboardTracking(false);
    return s;
}
bool acceptDialog(QDialog &box, QFormLayout *form) {
    form->addRow(WebDialog::actions(box));
    return WebDialog::exec(box) == QDialog::Accepted;
}
QPushButton *button(QBoxLayout *layout, const QString &text, std::function<void()> fn) {
    auto *b = new QPushButton(text);
    layout->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, b, [fn = std::move(fn)] { fn(); });
    return b;
}
void saveCsv(QWidget *parent, const QString &name, const QByteArray &data) {
    const auto path = QFileDialog::getSaveFileName(parent->window(), "导出数据", name, "CSV (*.csv)");
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        WebDialog::warning(parent, "导出失败", file.errorString());
}
QByteArray csvName(QString text) {
    if (text.startsWith('=') || text.startsWith('+') || text.startsWith('-') || text.startsWith('@'))
        text.prepend('\'');
    return '"' + text.replace("\"", "\"\"").toUtf8() + '"';
}

bool History::append(double ms, quint64 id, const QMap<QString, double> &input, qint64 hostMs, quint64 batch) {
    if (!std::isfinite(ms))
        return false;
    Sample s{ms, id, {}, clockLabel.isEmpty() ? qint64(ms) : hostMs, batch ? batch : id};
    s.v.fill(missing);
    bool any = false;
    for (auto it = input.cbegin(); it != input.cend(); ++it) {
        if (!std::isfinite(it.value()) || it.key().isEmpty())
            continue;
        int i = names.indexOf(it.key());
        if (i < 0) {
            if (names.size() >= maxChannels)
                continue;
            i = names.size();
            names.append(it.key());
        }
        s.v[i] = it.value();
        any = true;
        auto &points = spectrumPoints[i];
        const SpectrumPoint point{ms, it.value()};
        if (points.isEmpty() || points.constLast().ms <= ms) {
            points.append(point);
        } else {
            // 与波形一样，迟到的数据按时刻排序，同一时刻按到达顺序排列。
            auto pos = std::upper_bound(points.cbegin(), points.cend(), ms,
                                        [](double t, const SpectrumPoint &p) { return t < p.ms; });
            points.insert(pos, point);
        }
        if (points.size() > maxFftSize)
            points.removeFirst();
    }
    if (!any)
        return false;
    if (samples.empty() || samples.back().ms <= ms) {
        samples.push_back(s);
    } else {
        // 迟到的帧插在已有同毫秒样本之后，保留接收顺序。
        auto pos = std::upper_bound(samples.begin(), samples.end(), ms,
                                    [](double t, const Sample &a) { return t < a.ms; });
        samples.insert(pos, s);
    }
    // 同时限制样本数量和缓存时长，避免高采样率或重复时间戳占用过多内存。
    while (samples.size() > 120000 || double(samples.back().ms) - samples.front().ms > 120000.)
        samples.pop_front();
    return true;
}

Samples::const_iterator History::beginAt(double start) const {
    return std::lower_bound(samples.begin(), samples.end(), start,
                            [](const Sample &s, double t) { return s.ms < t; });
}

bool sameSampleTime(double a, double b, double reference) {
    // 限制在 0.1 ns 以内，避免长时间运行后把相邻纳秒的设备时间戳合并。
    const auto scale = std::max({std::abs(a), std::abs(b), std::abs(reference)});
    return std::abs(a - b) <= std::min(1e-7, 4 * std::numeric_limits<double>::epsilon() * scale);
}

double History::snapBoundary(double time, double reference) const {
    if (clockLabel.isEmpty())
        return time;
    const auto it = beginAt(time);
    if (it != samples.end() && sameSampleTime(time, it->ms, reference))
        return it->ms;
    if (it != samples.begin() && sameSampleTime(time, (it - 1)->ms, reference))
        return (it - 1)->ms;
    return time;
}

void Stats::add(double x) {
    if (!std::isfinite(x))
        return;
    lo = n ? std::min(lo, x) : x;
    hi = n ? std::max(hi, x) : x;
    mean += (x - mean) / ++n;
    last = x;
}

// 返回本次触发方向。沿触发先等待另一侧的有效样本，初始高电平不会触发上升沿。
int TriggerDetector::feed(int mode, double value, double level, double hysteresis) {
    if (!mode || !std::isfinite(value))
        return 0;
    const int before = side;
    if (hysteresis > 0) {
        if (value >= level + hysteresis)
            side = 1;
        else if (value <= level - hysteresis)
            side = -1;
    } else if (value == level) {
        // 零迟滞时，等于阈值可为单向触发重新布防，双沿模式则保持原方向。
        if (mode != Either)
            side = mode == Above || mode == Rising ? -1 : 1;
        return 0;
    } else
        side = value > level ? 1 : -1;
    if (before == side || (!before && mode >= Rising))
        return 0;
    if ((side > 0 && (mode == Above || mode == Rising)) ||
        (side < 0 && (mode == Below || mode == Falling)) || mode == Either)
        return side;
    return 0;
}

PulseMetrics measurePulse(const History &h, int channel, double start, double stop, const Stats &stats) {
    PulseMetrics m;
    auto fail = [&](const QString &why) {
        m.hint = why;
        return m;
    };
    if (stats.n < 2)
        return fail("样本不足");
    const double range = stats.hi - stats.lo;
    if (!(range > 0 && std::isfinite(range)))
        return fail("无有效幅值变化");
    const double mid = stats.lo + range * .5;
    // 45%/55% 双门限去抖。用线性插值得到 50% 交越时刻，避免把迟滞计入脉宽。
    TriggerDetector detector;
    double prev = missing, prevMs = 0, firstMs = 0, maxGap = 0, cross = 0;
    double rise = missing, fall = missing, high = 0, total = 0;
    double shortest = std::numeric_limits<double>::infinity(), longest = 0;
    for (auto it = h.beginAt(start); it != h.samples.end() && it->ms <= stop; ++it) {
        const double v = it->v[channel], ms = it->ms;
        if (!std::isfinite(v))
            continue;
        if (std::isfinite(prev)) {
            if (ms <= prevMs)
                return fail("时间戳重复，无法估计");
            maxGap = std::max(maxGap, ms - prevMs);
            if ((prev < mid && v >= mid) || (prev > mid && v <= mid))
                cross = prevMs + (ms - prevMs) * ((mid - prev) / (v - prev));
        } else
            firstMs = ms;
        const int edge = detector.feed(Either, v, mid, range * .05);
        if (edge > 0) {
            if (std::isfinite(rise) && fall > rise && cross > fall) {
                const double cycle = cross - rise;
                shortest = std::min(shortest, cycle);
                longest = std::max(longest, cycle);
                high += fall - rise;
                total += cycle;
                ++m.cycles;
            }
            rise = cross;
        } else if (edge < 0)
            fall = cross;
        prev = v;
        prevMs = ms;
    }
    if (m.cycles < 2)
        return fail("需至少两个完整周期");
    const double period = total / m.cycles;
    if (maxGap > 3 * (prevMs - firstMs) / (stats.n - 1) || maxGap > period * .4)
        return fail("采样间隔过大");
    if (longest - shortest > period * .2)
        return fail("周期波动过大");
    m.periodMs = period;
    m.frequencyHz = 1000. / period;
    m.dutyPercent = 100. * high / total;
    m.hint = QString("%1 个周期").arg(m.cycles);
    return m;
}

} // namespace wavetrace::analysis
