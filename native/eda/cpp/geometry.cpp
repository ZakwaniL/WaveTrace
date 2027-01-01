#include "source.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineF>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <cmath>

namespace EdaCpp {
namespace {
constexpr double symbolUnit = 0.254, mil = 0.0254;
using Row = QJsonArray;
double n(const QJsonValue &v, double missing = 0.) {
    if (v.isDouble()) return v.toDouble();
    if (v.isNull() || v.isUndefined() || (v.isString() && v.toString().isEmpty())) return missing;
    bool ok = false;
    const auto value = v.toString().toDouble(&ok);
    return ok && std::isfinite(value) ? value : qQNaN();
}
QString str(const QJsonValue &v) {
    return v.toVariant().toString().trimmed().left(160);
}
bool flag(const QJsonValue &v) { return v.toBool() || v.toInt() != 0; }
QPointF pt(const Row &a, int i, double scale) { return {n(a.at(i)) * scale, n(a.at(i + 1)) * scale}; }
void warn(QStringList &out, const QString &s) {
    if (!out.contains(s) && out.size() < 10) out.append(s);
}
bool validPoint(QPointF p) {
    return std::abs(p.x()) <= 2000 && std::abs(p.y()) <= 2000;
}

void ellipse(Graphic &g, QPointF center, double rx, double ry) {
    if (qFuzzyCompare(rx, ry)) {
        g.kind = "circle";
        g.points = {center, center + QPointF(rx, 0)};
        return;
    }
    g.kind = "polyline";
    for (int i = 0; i < 48; ++i) {
        const double t = qDegreesToRadians(7.5 * i);
        g.points.append(center + QPointF(rx * std::cos(t), ry * std::sin(t)));
    }
    g.points.append(g.points.first());
}

void symbolRow(Part &p, const Row &a, int unit, QStringList &warnings) {
    const auto type = a.at(0).toString();
    Graphic g;
    g.unit = unit;
    g.width = 0.254;
    if (type == "RECT") {
        g.kind = "rect";
        g.points = {pt(a, 2, symbolUnit), pt(a, 4, symbolUnit)};
    } else if (type == "POLY" || type == "POLYGON") {
        const auto pts = a.at(2).toArray();
        g.kind = type == "POLYGON" || flag(a.at(3)) ? "polygon" : "polyline";
        for (int i = 0; i + 1 < pts.size(); i += 2) {
            const auto pos = pt(pts, i, symbolUnit);
            if (g.points.isEmpty() || pos != g.points.last()) g.points.append(pos);
        }
        if (g.points.size() < 2) return;
        if (g.points.size() == 2) g.kind = "line";
    } else if (type == "CIRCLE" || type == "ELLIPSE") {
        const auto c = pt(a, 2, symbolUnit);
        double rx = n(a.at(4)) * symbolUnit;
        double ry = type == "ELLIPSE" ? n(a.at(5)) * symbolUnit : rx;
        if (rx <= 0 || ry <= 0) return;
        ellipse(g, c, rx, ry);
    } else if (type == "ARC" && a.size() >= 8) {
        g.kind = "arc";
        g.points = {pt(a, 2, symbolUnit), pt(a, 4, symbolUnit), pt(a, 6, symbolUnit)};
    } else if (type == "TEXT") {
        g.kind = "text";
        g.points = {pt(a, 2, symbolUnit)};
        g.text = str(a.at(5));
        g.angle = n(a.at(4));
    } else {
        if (type == "BEZIER" || type == "PATH" || type == "IMAGE")
            warn(warnings, "符号包含未转换的图形 " + type);
        return;
    }
    p.symbolGraphics.append(g);
}

// KiCad polygons cannot contain arcs. Keep the entire filled contour together
// and bound each chord's sagitta by 0.5 micrometres (r * angle² / 8).
bool appendFillArc(QList<QPointF> &points, QPointF to, double sweep, int &budget) {
    const QPointF from = points.last(), d = to - from;
    const auto center = (from + to) / 2 + QPointF(-d.y(), d.x()) / (2 * std::tan(sweep / 2));
    const double radius = QLineF(center, from).length();
    if (!std::isfinite(radius) || radius <= 0) return false;
    const double maxStep = qMin(qDegreesToRadians(7.5), std::sqrt(8 * 0.0005 / radius));
    const double count = std::ceil(std::abs(sweep) / maxStep);
    if (count > budget || budget < 2) return false;
    const int segments = qMax(2, int(count));
    budget -= segments;
    const double start = std::atan2(from.y() - center.y(), from.x() - center.x());
    for (int j = 1; j < segments; ++j) {
        const double angle = start + sweep * j / segments;
        points.append(center + QPointF(std::cos(angle), std::sin(angle)) * radius);
    }
    points.append(to);
    return true;
}

// Unfilled outlines retain exact circular arcs. Never export partial fills.
QString outline(Part &p, const Row &path, Graphic g, QStringList &warnings, int &budget) {
    auto &dst = p.footprintGraphics;
    if (path.at(0) == "CIRCLE" || path.at(0) == "R") {
        const bool circle = path.at(0) == "CIRCLE";
        const QPointF start(n(path.at(1), qQNaN()) * mil, n(path.at(2), qQNaN()) * mil);
        const double w = n(path.at(3), qQNaN()) * mil;
        const double h = circle ? 0. : n(path.at(4), qQNaN()) * mil;
        const auto end = start + QPointF(w, -h);
        if (!validPoint(start) || !validPoint(end) ||
            (circle ? w <= 0 : w == 0 || h == 0))
            return QString("第 %1 层%2坐标或尺寸无效，请核对源文件")
                .arg(g.layer).arg(circle ? "圆形" : "矩形");
        g.kind = circle ? "circle" : "rect";
        g.points = {start, end};
        dst.append(g);
        return {};
    }
    if (!path.at(0).isDouble() || !path.at(1).isDouble()) {
        if (g.filled) return "无法识别填充轮廓，请核对源文件";
        warn(warnings, "部分非焊盘图形无法转换");
        return {};
    }
    QPointF from = pt(path, 0, mil);
    g.points = {from};
    const auto flush = [&] {
        if (g.points.size() > 1) {
            g.kind = g.points.size() == 2 ? "line" : g.filled ? "polygon" : "polyline";
            dst.append(g);
        }
        g.points = {from};
    };
    for (int i = 2; i < path.size();) {
        if (path.at(i) == "L") { ++i; continue; }
        if (path.at(i) == "ARC" && i + 3 < path.size()) {
            auto to = pt(path, i + 2, mil);
            const double sweep = n(path.at(i + 1));
            if (g.filled) {
                if (!path.at(i + 2).isDouble() || !path.at(i + 3).isDouble() || !validPoint(to) ||
                    !validPoint(from) || from == to || !(std::abs(sweep) > 0.001 && std::abs(sweep) < 359.999) ||
                    !appendFillArc(g.points, to, qDegreesToRadians(sweep), budget))
                    return "填充圆弧退化或过于复杂，请核对源文件";
                from = to;
                i += 4;
                continue;
            }
            flush();
            if (std::abs(sweep) < 359.999 && std::abs(sweep) > 0.001 && from != to) {
                auto d = to - from;
                auto middle = (from + to) / 2 + QPointF(d.y(), -d.x()) * (std::tan(qDegreesToRadians(sweep / 4)) / 2);
                g.kind = "arc";
                g.points = {from, middle, to};
                dst.append(g);
            } else warn(warnings, "含退化圆弧，请核对封装轮廓");
            from = to;
            g.points = {to};
            i += 4;
        } else if (path.at(i).isDouble() && path.at(i + 1).isDouble()) {
            auto to = pt(path, i, mil);
            if (from != to) g.points.append(to);
            from = to;
            i += 2;
        } else {
            if (g.filled) return "不支持的填充轮廓命令，请核对源文件";
            warn(warnings, "部分轮廓命令无法转换");
            break;
        }
    }
    if (g.filled && g.points.size() < (g.points.first() == g.points.last() ? 4 : 3))
        return "填充轮廓点数不足，请核对源文件";
    flush();
    return {};
}

QString padShape(Pad &pad, const QString &shape, double corner) {
    if (shape == "RECT") {
        if (!std::isfinite(corner)) return "焊盘圆角参数无效";
        pad.radius = qBound(0.0, corner / 100, 0.5) * qMin(pad.width, pad.height);
        pad.shape = pad.radius > 0 ? "roundrect" : "rect";
    } else if (shape == "ELLIPSE" || shape == "OVAL" || shape == "ROUND" || shape == "CIRCLE") {
        pad.shape = qFuzzyCompare(pad.width, pad.height) ? "circle" : "oval";
    } else return "不支持的焊盘几何形状 " + shape.left(40) + "，请导出源文件核对";
    return {};
}

QString footprintRow(Part &p, const Row &a, QStringList &warnings, int &budget) {
    const auto type = a.at(0).toString();
    // Component markings (including pin 1) belong on the assembly drawing, not on copper.
    const int sourceLayer = a.at(4).toInt();
    const int layer = sourceLayer == 49 && (type == "FILL" || type == "POLY") ? 9 : sourceLayer;
    if (type == "PAD") {
        Pad pad;
        pad.layer = layer;
        pad.number = str(a.at(5));
        if (layer == 1 || layer == 2) {
            const double paste = n(a.at(layer == 1 ? 19 : 20));
            if (!std::isfinite(paste)) return "焊盘锡膏参数无效";
            pad.paste = paste > -3000;
        }
        pad.pos = pt(a, 6, mil);
        pad.angle = n(a.at(8));
        const Row hole = a.at(9).toArray(), copper = a.at(10).toArray();
        pad.width = n(copper.at(1)) * mil;
        pad.height = n(copper.at(2)) * mil;
        const QString err = padShape(pad, str(copper.at(0)), n(copper.at(3)));
        if (!err.isEmpty()) return err;
        if (!hole.isEmpty()) {
            pad.drillX = n(hole.at(1)) * mil;
            pad.drillY = n(hole.at(2)) * mil;
            if (pad.drillY == 0) pad.drillY = pad.drillX;
            if (pad.drillX != pad.drillY) {
                const double offset = std::remainder(n(a.at(14)), 180.);
                if (!std::isfinite(offset)) return "槽孔角度无效";
                if (std::abs(std::abs(offset) - 90) < .01) qSwap(pad.drillX, pad.drillY);
                else if (std::abs(offset) > .01) return "不支持斜向槽孔，请核对源文件";
            }
            if (pad.drillX > 0 && !(std::abs(n(a.at(12))) <= .1 && std::abs(n(a.at(13))) <= .1))
                return "不支持偏心钻孔，请核对源文件";
            pad.plated = !a.at(15).isDouble() || flag(a.at(15));
        }
        if (!a.at(11).toArray().isEmpty()) warn(warnings, "多层焊盘使用主焊盘尺寸，请核对层叠");
        p.pads.append(pad);
    } else if (type == "POLY" || type == "FILL") {
        if (layer == 1 || layer == 2 || layer == 12)
            return "封装包含独立铜皮，请导出源文件核对";
        // Pro layers 5/6 are independent solder-mask openings, 7/8 are paste.
        if ((layer < 3 || layer > 11) && layer != 13) return {};
        Graphic g;
        g.layer = layer;
        const double stroke = n(a.at(5)) * mil;
        if (!std::isfinite(stroke)) return "封装轮廓线宽无效";
        g.width = qMax(0.01, stroke);
        g.filled = type == "FILL";
        if (!g.filled) return outline(p, a.at(6).toArray(), g, warnings, budget);
        const auto paths = a.at(7).toArray();
        if (paths.isEmpty()) return "填充轮廓为空，请核对源文件";
        for (const auto &path : paths) {
            const auto error = outline(p, path.toArray(), g, warnings, budget);
            if (!error.isEmpty()) return error;
        }
    } else if (type == "HOLE" || type == "VIA" || type == "SLOT") {
        return "封装含独立孔或过孔，请导出源文件核对";
    }
    return {};
}

QString pro(Part &p, const QString &text, bool symbol, QStringList &warnings) {
    QHash<QString, int> pins;
    int unit = 0;
    int arcBudget = 1000000;
    bool header = false;
    for (const auto &line : text.split('\n', Qt::SkipEmptyParts)) {
        if (line.trimmed().isEmpty()) continue;
        const auto doc = QJsonDocument::fromJson(line.toUtf8());
        if (!doc.isArray()) return "元件记录损坏";
        const auto a = doc.array();
        const auto type = a.at(0).toString();
        if (type == "DOCTYPE") {
            header = a.at(1) == (symbol ? "SYMBOL" : "FOOTPRINT");
            if (!header) return "文档类型与元件不匹配";
        } else if (!symbol) {
            const auto error = footprintRow(p, a, warnings, arcBudget);
            if (!error.isEmpty()) return error;
        } else if (type == "PART") {
            pins.clear();
            p.units = ++unit;
        } else if (type == "PIN") {
            Pin pin;
            pin.pos = pt(a, 4, symbolUnit);
            pin.length = n(a.at(6)) * symbolUnit;
            pin.angle = n(a.at(7));
            pin.unit = p.units;
            pin.inverted = flag(a.at(9));
            pin.clock = flag(a.at(10));
            pin.hidden = a.at(2).isDouble() && !flag(a.at(2));
            pins.insert(str(a.at(1)), p.pins.size());
            p.pins.append(pin);
        } else if (type == "ATTR") {
            const int index = pins.value(str(a.at(2)), -1);
            if (index < 0) continue;
            const auto key = str(a.at(3)).toUpper(), value = str(a.at(4));
            auto &pin = p.pins[index];
            if (key == "NUMBER") pin.number = value;
            else if (key == "NAME") pin.name = value;
            else if (key == "PIN TYPE") pin.type = value.toUpper();
        } else symbolRow(p, a, p.units, warnings);
        if (p.units > 512 || p.pins.size() > 10000 || p.pads.size() > 10000 ||
            p.footprintGraphics.size() + p.symbolGraphics.size() > 50000) return "元件几何数据超限";
    }
    return header ? QString() : "缺少元件文档类型";
}

// Standard documents use inverted screen Y coordinates and 10 mil units.
QString standard(Part &p, const QJsonObject &data, bool symbol, QStringList &warnings) {
    const auto head = data["head"].toObject();
    const double x = n(head["x"]), y = n(head["y"]);
    const auto point = [x, y](const QStringList &v, int i) {
        return QPointF(v.value(i).toDouble() - x, y - v.value(i + 1).toDouble()) * symbolUnit;
    };
    const auto shapes = data["shape"].toArray();
    if (shapes.size() > 50000) return "元件记录超限";
    for (const auto &value : shapes) {
        const auto row = value.toString();
        const auto cols = row.section("^^", 0, 0).split('~');
        const auto type = cols.value(0);
        Graphic g;
        if (symbol && type == "P") {
            const auto fields = row.split("^^");
            Pin pin;
            pin.pos = point(cols, 4);
            pin.number = fields.value(4).section('~', 4, 4).trimmed();
            if (pin.number.isEmpty()) pin.number = cols.value(3);
            pin.name = fields.value(3).section('~', 4, 4);
            pin.type = QStringList{"PASSIVE","IN","OUT","BI","PWR"}.value(cols.value(2).toInt());
            pin.angle = std::fmod(cols.value(6).toDouble() + 180, 360);
            static const QRegularExpression length(R"([hv]\s*([+-]?[0-9.]+))");
            const auto match = length.match(fields.value(2));
            if (!match.hasMatch()) return "标准版引脚路径无法解析";
            pin.length = std::abs(match.captured(1).toDouble()) * symbolUnit;
            pin.inverted = fields.value(5).startsWith("1~");
            pin.clock = fields.value(6).startsWith("1~");
            p.pins.append(pin);
            continue;
        }
        if (!symbol && type == "PAD") {
            Pad pad;
            pad.pos = point(cols, 2);
            pad.width = cols.value(4).toDouble() * symbolUnit;
            pad.height = cols.value(5).toDouble() * symbolUnit;
            pad.layer = cols.value(6).toInt();
            if (pad.layer == 11) pad.layer = 12;
            pad.number = cols.value(8).trimmed();
            pad.drillX = pad.drillY = cols.value(9).toDouble() * 2 * symbolUnit;
            pad.angle = n(cols.value(11));
            pad.plated = cols.value(15) != "N";
            if (cols.value(13).toDouble() > 0) return "请核对标准版槽孔";
            const auto err = padShape(pad, cols.value(1), 0);
            if (!err.isEmpty()) return err;
            p.pads.append(pad);
            continue;
        }
        if (symbol && type == "R") {
            const auto start = point(cols, 1);
            g.kind = "rect";
            g.points = {start, start + QPointF(cols.value(5).toDouble(), -cols.value(6).toDouble()) * symbolUnit};
        } else if ((symbol && type == "E") || (!symbol && type == "CIRCLE")) {
            const auto center = point(cols, 1);
            const double rx = cols.value(3).toDouble() * symbolUnit;
            const double ry = symbol ? cols.value(4).toDouble() * symbolUnit : rx;
            if (rx <= 0 || ry <= 0) {
                warn(warnings, "圆或椭圆半径无效，请核对原图");
                continue;
            }
            ellipse(g, center, rx, ry);
            if (!symbol) { g.layer = cols.value(5).toInt(); g.width = cols.value(4).toDouble() * symbolUnit; }
        } else if ((symbol && (type == "PL" || type == "PG")) || (!symbol && type == "TRACK")) {
            g.kind = type == "PG" ? "polygon" : "polyline";
            const auto points = cols.value(symbol ? 1 : 4).simplified().split(' ');
            for (int i = 0; i + 1 < points.size(); i += 2) g.points.append(point(points, i));
            if (g.points.size() < 2) continue;
            if (!symbol) { g.layer = cols.value(2).toInt(); g.width = cols.value(1).toDouble() * symbolUnit; }
        } else if (!symbol && type == "HOLE") {
            Pad hole;
            hole.pos = point(cols, 1);
            hole.layer = 12;
            hole.shape = "circle";
            hole.plated = false;
            hole.drillX = hole.drillY = hole.width = hole.height = cols.value(3).toDouble() * 2 * symbolUnit;
            p.pads.append(hole);
            continue;
        } else {
            if (!symbol && (type == "VIA" || (type == "SOLIDREGION" && cols.value(1).toInt() <= 2)))
                return "标准版封装含独立铜皮或过孔";
            if (type != "SVGNODE" && type != "SOLIDREGION")
                warn(warnings, "部分标准版辅助图形未转换，请核对原图");
            continue;
        }
        if (!symbol && (g.layer == 1 || g.layer == 2)) return "封装有独立走线，请核对源文件";
        if (symbol) p.symbolGraphics.append(g);
        else if (g.layer == 3 || g.layer == 4) p.footprintGraphics.append(g);
    }
    return {};
}
} // namespace

QString parseGeometry(Part &p, const QJsonValue &data, bool symbol, QStringList &warnings) {
    const auto err = data.isObject() ? standard(p, data.toObject(), symbol, warnings)
                                     : pro(p, data.toString(), symbol, warnings);
    if (!err.isEmpty()) return err;
    if (symbol && p.pins.isEmpty()) return "未找到可用的引脚";
    if (!symbol && p.pads.isEmpty()) return "未找到可用的焊盘";
    for (const auto &pin : std::as_const(p.pins))
        if (pin.number.isEmpty() || !validPoint(pin.pos) || !(pin.length >= 0 && pin.length <= 2000) ||
            !(std::abs(pin.angle) <= 3600)) return "引脚编号或坐标异常";
    for (const auto &pad : std::as_const(p.pads)) {
        if (!validPoint(pad.pos) || !(pad.width > 0 && pad.width <= 1000 && pad.height > 0 && pad.height <= 1000) ||
            !(pad.drillX >= 0 && pad.drillX <= 1000 && pad.drillY >= 0 && pad.drillY <= 1000) ||
            !(std::abs(pad.angle) <= 3600) || !std::isfinite(pad.radius) ||
            (pad.layer != 1 && pad.layer != 2 && pad.layer != 12) ||
            (pad.layer == 12) != (pad.drillX > 0 && pad.drillY > 0))
            return "焊盘 " + pad.number + " 的层、坐标、角度、尺寸或孔径异常";
    }
    const auto &graphics = symbol ? p.symbolGraphics : p.footprintGraphics;
    for (const auto &g : graphics) {
        if (!(g.width >= 0 && g.width <= 100 && std::abs(g.angle) <= 3600)) return "图形参数异常";
        for (const auto &pos : g.points)
            if (!validPoint(pos)) return "图形坐标异常";
    }
    return {};
}
} // namespace EdaCpp
