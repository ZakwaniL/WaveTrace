#include "canvas_model.h"
#include "analysis/attitude.h"
#include "analysis/spectrum.h"
#include "analysis/wave_scope.h"

#include <QJsonArray>
#include <algorithm>
#include <cmath>

namespace WebCanvas {
namespace {
using namespace wavetrace::analysis;

// 预览压缩只影响传输；取样、触发、统计、游标定位和导出始终查原始序列。
// 每个时间桶按到达顺序输出首、极小、极大、末点，保留同毫秒内的瞬态。
struct Envelope {
    QJsonArray points;
    int bin = -1;
    int count = 0, minAt = 0, maxAt = 0;
    QPointF first, low, high, last;
    void add(QPointF point) {
        points.append(point.x());
        points.append(point.y());
    }
    void flush() {
        if (!count)
            return;
        add(first);
        auto extreme = [&](int at, QPointF p) {
            if (at && at < count - 1)
                add(p);
        };
        if (minAt < maxAt)
            extreme(minAt, low);
        extreme(maxAt, high);
        if (minAt > maxAt)
            extreme(minAt, low);
        if (count > 1)
            add(last);
        count = 0;
    }
    void push(int column, double t, double v) {
        if (!std::isfinite(v))
            return;
        if (column != bin) {
            flush();
            bin = column;
        }
        QPointF p(t, v);
        if (!count)
            first = p;
        if (!count || v < low.y()) {
            low = p;
            minAt = count;
        }
        if (!count || v > high.y()) {
            high = p;
            maxAt = count;
        }
        last = p;
        ++count;
    }
};

QJsonObject scopeData(Scope &scope) {
    const auto &history = scope.dataSet();
    const auto &names = history.names;
    const double start = scope.left(), end = scope.right();
    const int bins = std::clamp(4800 / std::max(1, int(names.size())), 300, 1400);
    auto column = [&](double t) { return int((t - start) * bins / scope.span); };
    auto cursor = [&](const std::optional<Sample> &mark) -> QJsonValue {
        if (!mark)
            return QJsonValue::Null;
        QJsonArray values;
        for (int i = 0; i < names.size(); ++i)
            values.append(mark->v[i]);
        return QJsonObject{{"ms", mark->ms}, {"frame", qint64(mark->id)}, {"values", values}};
    };
    std::array<Envelope, maxChannels> lines;
    scope.stats.fill(Stats{});
    for (auto it = history.beginAt(start); it != history.samples.end() && it->ms <= end; ++it) {
        for (int i = 0; i < names.size(); ++i) {
            const auto value = it->v[i];
            scope.stats[i].add(value);
            lines[i].push(column(it->ms), it->ms - start, value);
        }
    }
    QJsonArray rows;
    int measuring = -1;
    for (int i = 0; i < names.size(); ++i) {
        lines[i].flush();
        const auto &s = scope.stats[i];
        const bool visible = !scope.hidden.contains(names[i]);
        if (visible && (measuring < 0 || names[i] == scope.metricChannel))
            measuring = i;
        rows.append(QJsonObject{{"label", names[i].left(128)},
                                {"visible", visible},
                                {"color", color(i).name()},
                                {"min", s.lo},
                                {"max", s.hi},
                                {"mean", s.n ? s.mean : missing},
                                {"count", s.n},
                                {"last", s.last},
                                {"points", visible ? lines[i].points : QJsonArray{}}});
    }
    Envelope comparison;
    if (!scope.comparison.isEmpty()) {
        const double offset =
            (history.samples.empty() ? 0. : double(history.samples.back().ms)) - scope.comparison.back().x();
        for (const auto &p : scope.comparison) {
            const double t = p.x() + offset;
            if (t >= start && t <= end)
                comparison.push(column(t), t - start, p.y());
        }
        comparison.flush();
    }
    QJsonArray markers;
    auto mark = [&](const Scope::Link &link, bool fault) {
        if (!link.anchor || link.ms < start || link.ms > end || history.samples.empty() ||
            link.ms < history.samples.front().ms || link.ms > history.samples.back().ms)
            return;
        markers.append(QJsonObject{{"ms", link.ms}, {"frame", qint64(link.id)}, {"error", fault}});
    };
    for (const auto &record : scope.captures)
        mark(record.info.link, false);
    for (const auto &fault : scope.faults)
        mark(fault, true);
    return {{"channels", rows},
            {"clock", history.clockLabel}, {"markers", markers},
            {"measurement", scope.measurement(measuring)},
            {"triggerMs", scope.viewingCapture() ? QJsonValue(scope.capture->trigger.ms) : QJsonValue(QJsonValue::Null)},
            {"limited", scope.viewingCapture() && scope.capture->limited},
            {"end", end},
            {"span", scope.span},
            {"frozen", scope.paused},
            {"manual", scope.manual},
            {"low", scope.yLow},
            {"high", scope.yHigh},
            {"a", cursor(scope.a)},
            {"b", cursor(scope.b)},
            {"comparison", comparison.points},
            {"reference", scope.comparisonName.left(128)}};
}

bool scopeAction(Scope &scope, const QJsonObject &action) {
    const auto op = action["op"].toString();
    const auto &data = scope.dataSet();
    if (op == "inspect") {
        const auto frame = action["frame"].toInteger();
        const auto type = frame > 0 ? scope.details(frame).value("kind").toString() : QString();
        if (!scope.inspect || (type != "error" && type != "capture"))
            return false;
        scope.inspect(frame);
    } else if (op == "measure") {
        const int index = action["index"].toInt(-1);
        if (index < 0 || index >= data.names.size() || scope.hidden.contains(data.names[index]))
            return false;
        scope.metricChannel = data.names[index];
    } else if (op == "channel") {
        const int index = action["index"].toInt(-1);
        if (index < 0 || index >= data.names.size())
            return false;
        const auto &name = data.names[index];
        if (action["isolate"].toBool()) {
            const auto &hidden = scope.hidden;
            const bool isolated = !hidden.contains(name) &&
                                  std::all_of(data.names.begin(), data.names.end(), [&](const QString &key) {
                                      return key == name || hidden.contains(key);
                                  });
            scope.hidden.clear();
            if (!isolated)
                for (const auto &other : data.names)
                    if (name != other)
                        scope.hidden.insert(other);
        } else if (!scope.hidden.remove(name))
            scope.hidden.insert(name);
    } else if (op == "reset") {
        scope.resetView();
    } else if (data.samples.empty()) {
        return false;
    } else if (op == "zoom") {
        const double anchor = action["anchor"].toDouble(-1);
        const double delta = action["steps"].toDouble();
        if (!(anchor >= 0 && anchor <= 1 && delta && std::abs(delta) <= 16))
            return false;
        scope.freeze();
        const double minimum = !data.clockLabel.isEmpty() ? .001 : scope.viewingCapture() ? 1. : 250.;
        const double span = std::clamp(scope.span * std::pow(.8, delta), minimum, 120000.);
        scope.end += (span - scope.span) * (1. - anchor);
        scope.span = span;
        scope.clampEnd();
    } else if (op == "pan") {
        const double fraction = action["fraction"].toDouble();
        if (!(std::abs(fraction) <= 32 && fraction))
            return false;
        scope.freeze();
        scope.end -= fraction * scope.span;
        scope.clampEnd();
    } else if (op == "cursor") {
        const double ms = action["ms"].toDouble(missing);
        if (!(ms >= scope.left() && ms <= scope.right()))
            return false;
        auto it = data.beginAt(ms);
        if (it == data.samples.end() || (it != data.samples.begin() && ms - (it - 1)->ms <= it->ms - ms))
            --it;
        if (it->ms < scope.left() || it->ms > scope.right())
            return false;
        const Sample point = *it;
        scope.freeze();
        if (action["secondary"].toBool())
            scope.b = point;
        else {
            scope.a = point;
            if (scope.select)
                scope.select(point.id);
        }
    } else
        return false;
    return true;
}
} // namespace

QJsonArray trend(const QVector<double> &values) {
    Envelope line;
    for (qsizetype i = 0; i < values.size(); ++i)
        line.push(int(i * 1200 / values.size()), double(i), values[i]);
    line.flush();
    return line.points;
}

QJsonObject describe(QWidget *widget) {
    if (!widget)
        return {};
    QJsonObject result;
    if (auto *plot = dynamic_cast<Source *>(widget)) {
        result = plot->plotData();
    } else if (auto *scope = dynamic_cast<Scope *>(widget)) {
        result = scopeData(*scope);
    } else if (auto *view = dynamic_cast<AxisView *>(widget)) {
        // 浏览器只绘制后端解算的姿态，串口丢包、回放和自定义映射不会在两端产生积分漂移。
        const auto &model = *view->model;
        const auto q = model.shown().normalized();
        result = {{"quaternion", QJsonArray{q.scalar(), q.x(), q.y(), q.z()}},
                  {"valid", model.mode != Orientation::Idle},
                  {"source", model.source()},
                  {"relative", model.relative},
                  {"guides", view->guides},
                  {"camera", QJsonArray{view->azimuth, view->tilt, view->cameraRevision}}};
    } else if (auto *spectrum = dynamic_cast<SpectrumView *>(widget)) {
        result = spectrum->snapshot();
    } else
        return {};
    result["instrument"] = widget->property("webCanvas").toString();
    return result;
}

bool apply(QWidget *widget, const QJsonObject &action) {
    if (!widget || !widget->isEnabled())
        return false;
    if (auto *scope = dynamic_cast<Scope *>(widget))
        return scopeAction(*scope, action);
    if (auto *plot = dynamic_cast<Source *>(widget))
        return plot->plotAction(action);
    return false;
}
} // namespace WebCanvas
