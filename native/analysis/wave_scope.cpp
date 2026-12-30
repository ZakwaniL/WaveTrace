#include "wave_scope.h"

#include <QDateTime>
#include <QPainter>
#include <QVariant>
#include <algorithm>
#include <cmath>

namespace wavetrace::analysis {
// 像素列内按实际时间顺序保留首尾值和极值，缩小时不丢失单点尖峰。
struct Envelope {
    int column = -1, seq = 0, minSeq = 0, maxSeq = 0;
    QPointF low, high, first, last;
    QPolygonF line;
    void finish() {
        if (seq == 0)
            return;
        line << first;
        if (minSeq < maxSeq) {
            if (minSeq > 0)
                line << low;
            if (maxSeq + 1 < seq)
                line << high;
        } else {
            if (maxSeq > 0)
                line << high;
            if (minSeq + 1 < seq)
                line << low;
        }
        if (seq > 1)
            line << last;
        seq = 0;
    }
    void push(QPointF pt) {
        if (int(pt.x()) != column) {
            finish();
            column = int(pt.x());
        }
        if (!seq)
            first = pt;
        if (!seq || pt.y() < low.y()) {
            low = pt;
            minSeq = seq;
        }
        if (!seq || pt.y() > high.y()) {
            high = pt;
            maxSeq = seq;
        }
        last = pt;
        ++seq;
    }
};

Scope::Scope(History *h) : live(h) {
    setProperty("webCanvas", "scope");
    setMinimumSize(260, 170);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

const History &Scope::dataSet() const {
    if (browsing)
        return *browsing;
    return paused ? frozen : *live;
}

double Scope::right() const {
    return paused ? end : live->samples.empty() ? 0. : double(live->samples.back().ms);
}

double Scope::left() const {
    const auto stop = right();
    return dataSet().snapBoundary(stop - span, stop);
}

void Scope::clampEnd() {
    const auto &samples = dataSet().samples;
    if (samples.empty())
        return;
    const double last = viewingCapture() ? capture->end : double(samples.back().ms);
    end = std::clamp(end, last - 120000. + span, last);
}

// 冻结的是一份独立快照。后台采集继续淘汰旧数据，游标和 CSV 导出仍使用快照。
void Scope::freeze() {
    if (!paused) {
        capture.reset();
        end = right();
        frozen = *live;
        paused = true;
        if (change)
            change();
    }
}

void Scope::freezeTrigger(double start, double stop, const Sample &trigger, bool limited, Link link, bool repeat) {
    if (paused)
        return;
    auto first = live->beginAt(start);
    const auto last = std::upper_bound(first, live->samples.cend(), stop,
                                      [](double t, const Sample &s) { return t < s.ms; });
    if (first == last)
        return;
    const auto count = last - first;
    while (!captures.empty() && (captures.size() >= 8 || archivedSamples + count > 240000)) {
        archivedSamples -= qsizetype(captures.front().data.samples.size());
        captures.pop_front();
    }
    Saved saved{{start, stop, trigger, limited, std::move(link)}, {}};
    saved.data.names = live->names;
    saved.data.clockLabel = live->clockLabel;
    saved.data.samples.assign(first, last);
    archivedSamples += count;
    captures.push_back(std::move(saved));
    if (!repeat)
        openCapture(trigger.id);
}

void Scope::clearCaptures() {
    if (capture)
        resume();
    captures.clear();
    archivedSamples = 0;
}

bool Scope::openCapture(quint64 frame) {
    auto it = std::find_if(captures.rbegin(), captures.rend(),
                           [frame](const Saved &s) { return s.info.trigger.id == frame; });
    if (it == captures.rend())
        return false;
    browsing.reset();
    capture = it->info;
    frozen = it->data;
    paused = true;
    resetView();
    if (change)
        change();
    return true;
}

QJsonObject Scope::Link::describe(bool payload) const {
    QJsonObject item{{"frame", qint64(id)}, {"batch", qint64(batch)}, {"anchor", qint64(anchor)},
                     {"hostMs", hostMs}, {"ms", ms}, {"size", size}, {"truncated", bytes.size() < size}};
    if (payload) {
        item["note"] = note;
        item["hex"] = QString::fromLatin1(bytes.toHex(' '));
    }
    return item;
}

QJsonArray Scope::historyItems() const {
    QJsonArray result;
    for (const auto &saved : captures) {
        auto item = saved.info.link.describe();
        item["start"] = saved.info.start;
        item["end"] = saved.info.end;
        item["limited"] = saved.info.limited;
        item["count"] = qint64(saved.data.samples.size());
        item["selected"] = capture && capture->trigger.id == saved.info.trigger.id;
        result.append(item);
    }
    return result;
}

QJsonObject Scope::details(quint64 frame, bool payload) const {
    for (const auto &fault : faults)
        if (fault.id == frame) {
            auto result = fault.describe(payload);
            result["kind"] = "error";
            return result;
        }
    for (const auto &saved : captures)
        if (saved.info.trigger.id == frame) {
            auto result = saved.info.link.describe(payload);
            result["kind"] = "capture";
            return result;
        }
    auto lookup = [frame](const History &history) {
        for (auto it = history.samples.crbegin(); it != history.samples.crend(); ++it)
            if (it->id == frame)
                return QJsonObject{{"frame", qint64(it->id)}, {"batch", qint64(it->batch)},
                                   {"kind", "sample"}, {"ms", it->ms}, {"hostMs", it->hostMs}};
        return QJsonObject{};
    };
    auto result = lookup(dataSet());
    if (result.isEmpty() && browsing)
        result = lookup(frozen);
    if (result.isEmpty() && paused)
        result = lookup(*live);
    // 快照中的非触发帧也可能已被实时缓存淘汰，仍可通过它定位原始接收批次。
    for (auto it = captures.crbegin(); result.isEmpty() && it != captures.crend(); ++it)
        result = lookup(it->data);
    return result;
}

void Scope::resetView() {
    if (viewingCapture()) {
        span = std::max(1., capture->end - capture->start);
        end = capture->end;
        a = capture->trigger;
        b.reset();
        return;
    }
    span = seconds * 1000;
    end = paused && !dataSet().samples.empty() ? dataSet().samples.back().ms : 0;
    a.reset();
    b.reset();
}

void Scope::returnToCapture() {
    if (!browsing)
        return;
    browsing.reset();
    resetView();
    if (change)
        change();
}

void Scope::resume() {
    browsing.reset();
    frozen = History();
    capture.reset();
    paused = false;
    resetView();
    if (change)
        change();
}

bool Scope::locate(quint64 id) {
    auto find = [id](const Samples &samples) -> std::optional<Sample> {
        auto it =
            std::find_if(samples.crbegin(), samples.crend(), [id](const Sample &s) { return s.id == id; });
        if (it != samples.crend())
            return *it;
        return {};
    };
    auto sample = paused ? find(frozen.samples) : std::optional<Sample>{};
    if (sample) {
        returnToCapture();
    } else if (!browsing || !(sample = find(browsing->samples))) {
        sample = find(live->samples);
        if (!sample) {
            for (auto it = captures.crbegin(); it != captures.crend(); ++it) {
                sample = find(it->data.samples);
                if (sample) {
                    openCapture(it->info.trigger.id);
                    a = sample;
                    return true;
                }
            }
            return false;
        }
        if (capture) {
            browsing = *live;
            resetView();
            if (change)
                change();
        } else {
            paused = false;
            freeze();
        }
    }
    a = sample;
    if (a->ms < left() || a->ms > right()) {
        end = a->ms + span * .5;
        clampEnd();
    }
    return true;
}

QByteArray Scope::csv() const {
    const auto &h = dataSet();
    QByteArray out("timestamp_iso,unix_ms,frame_id");
    if (!h.clockLabel.isEmpty())
        out += ",sample_ms";
    for (const auto &name : h.names)
        if (!hidden.contains(name))
            out += ',' + csvName(name);
    out += "\r\n";
    for (auto it = h.beginAt(left()); it != h.samples.end() && it->ms <= right(); ++it) {
        out += QDateTime::fromMSecsSinceEpoch(it->hostMs).toUTC().toString(Qt::ISODateWithMs).toUtf8();
        out += ',' + QByteArray::number(it->hostMs) + ',' + QByteArray::number(it->id);
        if (!h.clockLabel.isEmpty())
            out += ',' + QByteArray::number(it->ms, 'g', 17);
        for (int i = 0; i < h.names.size(); ++i)
            if (!hidden.contains(h.names[i])) {
                out += ',';
                if (std::isfinite(it->v[i]))
                    out += QByteArray::number(it->v[i], 'g', 17);
            }
        out += "\r\n";
    }
    return out;
}

void Scope::updateStats() {
    const auto &h = dataSet();
    stats.fill(Stats{});
    const auto stop = right();
    for (auto it = h.beginAt(left()); it != h.samples.end() && it->ms <= stop; ++it)
        for (int i = 0; i < h.names.size(); ++i)
            stats[i].add(it->v[i]);
}

QJsonObject Scope::measurement(int channel) const {
    const auto &h = dataSet();
    if (channel < 0 || channel >= h.names.size())
        return {};
    const auto &s = stats[channel];
    const auto pulse = measurePulse(h, channel, left(), right(), s);
    auto value = [](double x) { return std::isfinite(x) ? QJsonValue(x) : QJsonValue(QJsonValue::Null); };
    return {{"name", h.names[channel]}, {"count", s.n}, {"index", channel},
            {"peakToPeak", value(s.hi - s.lo)}, {"frequencyHz", value(pulse.frequencyHz)},
            {"periodMs", value(pulse.periodMs)}, {"dutyPercent", value(pulse.dutyPercent)},
            {"cycles", pulse.cycles}, {"hint", pulse.hint}};
}

QImage Scope::renderImage() {
    // 使用原始采样独立生成导出图，导出分辨率不受隐藏布局尺寸或屏幕缩放影响。
    QImage image(QSize(1440, 780), QImage::Format_RGB32);
    QPainter p(&image);
    renderPlot(p, image.size());
    p.end();
    return image;
}

void Scope::renderPlot(QPainter &p, QSize target) {
    const QRect bounds(QPoint(), target);
    p.fillRect(bounds, canvas);
    const auto &h = dataSet();
    const int cols = std::clamp(target.width() / 135, 2, 8);
    const int legend = ((int(h.names.size()) + cols - 1) / cols) * 26;
    QRectF r(68, 15 + legend, target.width() - 88, qMax(32, target.height() - 68 - legend));
    auto start = left(), stop = right();
    auto x = [&](double t) { return r.left() + (t - start) * r.width() / span; };
    double lo = missing, hi = missing;
    auto first = h.beginAt(start);
    updateStats();
    const auto &current = a;
    int count = 0;
    for (int i = 0; i < h.names.size(); ++i) {
        bool on = !hidden.contains(h.names[i]);
        if (on && stats[i].n) {
            lo = count ? std::min(lo, stats[i].lo) : stats[i].lo;
            hi = count ? std::max(hi, stats[i].hi) : stats[i].hi;
            ++count;
        }
        int cell = target.width() / cols, y = 5 + i / cols * 26, x0 = (i % cols) * cell + 12;
        p.setPen(Qt::NoPen);
        p.setBrush(on ? color(i) : grid);
        p.drawRoundedRect(QRect(x0, y + 6, 4, 11), 2, 2);
        p.setPen(on ? ink : dim);
        QString val = number(current ? current->v[i] : stats[i].last, 5);
        int limit = cell - 30 - p.fontMetrics().horizontalAdvance(val);
        p.drawText(QRect(x0 + 10, y, cell - 21, 22), Qt::AlignVCenter,
                   shorten(p, h.names[i], limit) + "  " + val);
    }
    // 参考录制与当前录制按各自的末帧对齐。
    double offset = comparison.isEmpty()
                        ? 0.
                        : (h.samples.empty() ? 0. : double(h.samples.back().ms)) - comparison.back().x();
    for (auto pt : comparison)
        if (pt.x() + offset >= start && pt.x() + offset <= stop) {
            lo = count ? std::min(lo, pt.y()) : pt.y();
            hi = count ? std::max(hi, pt.y()) : pt.y();
            ++count;
        }
    if (!count) {
        lo = -1;
        hi = 1;
    }
    if (manual) {
        lo = yLow;
        hi = yHigh;
    } else {
        double gap = hi > lo ? (hi - lo) * .09 : std::max(.1, std::abs(hi) * .1);
        lo -= gap;
        hi += gap;
    }
    auto y = [&](double v) { return r.bottom() - std::clamp((v - lo) / (hi - lo), -2., 3.) * r.height(); };
    int ny = std::clamp(int(r.height() / 55), 2, 8);
    int nx = r.width() >= 810 ? 10 : r.width() >= 395 ? 5 : r.width() >= 295 ? 4 : 2;
    for (int i = 0; i <= ny; ++i) {
        double yy = r.bottom() - r.height() * i / ny;
        p.setPen(grid);
        p.drawLine(QPointF(r.left(), yy), QPointF(r.right(), yy));
        p.setPen(dim);
        p.drawText(QRectF(0, yy - 10, 61, 20), Qt::AlignRight | Qt::AlignVCenter,
                   number(lo + (hi - lo) * i / ny, 4));
    }
    for (int i = 0; i <= nx; ++i) {
        double xx = r.left() + r.width() * i / nx;
        p.setPen(grid);
        p.drawLine(QPointF(xx, r.top()), QPointF(xx, r.bottom()));
        p.setPen(dim);
        p.drawText(QRectF(xx - 40, r.bottom() + 2, 80, 20), Qt::AlignCenter,
                   number(-span * (nx - i) / (nx * 1000.), 4) + " s");
    }
    if (!count) {
        p.setPen(dim);
        p.drawText(r, Qt::AlignCenter,
                   h.samples.empty() ? "等待遥测数据   ·   请连接设备或打开录制" : "当前窗口没有可见采样");
    } else {
        p.save();
        p.setClipRect(r.adjusted(-1, -1, 1, 1));
        p.setRenderHint(QPainter::Antialiasing);
        if (!comparison.isEmpty()) {
            Envelope ref;
            for (auto pt : comparison)
                if (pt.x() + offset >= start && pt.x() + offset <= stop)
                    ref.push({x(pt.x() + offset), y(pt.y())});
            ref.finish();
            p.setPen(QPen(ink, 1.6, Qt::DashLine));
            p.drawPolyline(ref.line);
            p.drawText(r.adjusted(8, 6, -8, 0), Qt::AlignTop | Qt::AlignRight,
                       "- - -  " + comparisonName + " 参考");
        }
        for (int i = 0; i < h.names.size(); ++i)
            if (stats[i].n && !hidden.contains(h.names[i])) {
                Envelope env;
                for (auto it = first; it != h.samples.end() && it->ms <= stop; ++it)
                    if (std::isfinite(it->v[i]))
                        env.push({x(it->ms), y(it->v[i])});
                env.finish();
                p.setPen(QPen(color(i), 1.65));
                p.drawPolyline(env.line);
                if (env.line.size() == 1) {
                    p.setBrush(color(i));
                    p.drawEllipse(env.line.first(), 2.5, 2.5);
                }
            }
        auto marker = [&](const std::optional<Sample> &s, QColor c, const QString &label) {
            if (!s || s->ms < start || s->ms > stop)
                return;
            double xx = x(s->ms);
            p.setPen(QPen(c, 1, Qt::DashLine));
            p.drawLine(QPointF(xx, r.top()), QPointF(xx, r.bottom()));
            p.setPen(c);
            p.drawText(QPointF(xx > r.right() - 25 ? xx - 16 : xx + 5, r.top() + 17), label);
            for (int i = 0; i < h.names.size(); ++i)
                if (!hidden.contains(h.names[i]) && std::isfinite(s->v[i])) {
                    p.setBrush(color(i));
                    p.setPen(canvas);
                    p.drawEllipse(QPointF(xx, y(s->v[i])), 4, 4);
                }
        };
        marker(a, ink, viewingCapture() && a && a->id == capture->trigger.id ? "触发" : "A");
        marker(b, color(2), "B");
        p.restore();
    }
    p.setPen(dim);
    const auto stamp = [&](double t) {
        return h.clockLabel.isEmpty() ? QDateTime::fromMSecsSinceEpoch(qint64(t)).toString("HH:mm:ss.zzz")
                                      : h.clockLabel + "  " + number(t, 9) + " ms";
    };
    QString desc = QString("%1   ·   %2 s   ·   %3")
                       .arg(viewingCapture() ? "触发冻结" : paused ? "已冻结" : "实时", number(span / 1000.),
                            stamp(stop));
    if (current)
        desc += QString("    #%1   %2")
                    .arg(current->id)
                    .arg(stamp(current->ms));
    if (a && b) {
        desc += "    Δt " + number(double(b->ms) - a->ms) + " ms";
        for (int i = 0; i < h.names.size(); ++i)
            if (!hidden.contains(h.names[i]) && std::isfinite(b->v[i] - a->v[i])) {
                desc += "    Δ" + h.names[i] + " " + number(b->v[i] - a->v[i]);
                break;
            }
    }
    p.drawText(bounds.adjusted(12, target.height() - 25, -10, -2), Qt::AlignVCenter,
               shorten(p, desc, target.width() - 25));
}

} // namespace wavetrace::analysis
