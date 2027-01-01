#include "kicad_io.h"
#include <QLineF>
#include <QMap>
#include <QSet>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace EdaCpp {
namespace {
using namespace KiCad;

// KiCad schematic coordinates point upwards. Board coordinates point downwards,
// including the local primitives of a custom pad. Do not mirror the 3D transform.
QString num(double value) {
    if (std::abs(value) < 0.0000005)
        return "0";
    QString text = QString::number(value, 'f', 6);
    while (text.endsWith('0'))
        text.chop(1);
    if (text.endsWith('.'))
        text.chop(1);
    return text;
}

QString xy(const QPointF &p, bool board) {
    return num(p.x()) + ' ' + num(board ? -p.y() : p.y());
}

QString points(const QList<QPointF> &ps, bool board) {
    QString s = "(pts";
    for (const auto &p : ps)
        s += " (xy " + xy(p, board) + ')';
    return s + ')';
}

QString pinType(const QString &raw) {
    static const QHash<QString, QString> names{
        {"IN", "input"}, {"INPUT", "input"}, {"OUT", "output"}, {"OUTPUT", "output"},
        {"BI", "bidirectional"}, {"IO", "bidirectional"}, {"I/O", "bidirectional"},
        {"BIDIRECTIONAL", "bidirectional"}, {"PWR", "power_in"}, {"POWER", "power_in"},
        {"POWER_IN", "power_in"}, {"POWER_OUT", "power_out"}, {"OPEN_COLLECTOR", "open_collector"},
        {"OPEN_EMITTER", "open_emitter"}, {"NC", "no_connect"}, {"NO_CONNECT", "no_connect"},
        {"TRI_STATE", "tri_state"}, {"UNSPECIFIED", "unspecified"}
    };
    return names.value(raw.trimmed().toUpper(), "passive");
}

QString pin(const Pin &p) {
    const QString style = p.clock ? (p.inverted ? "inverted_clock" : "clock")
                                  : (p.inverted ? "inverted" : "line");
    const int angle = ((qRound(std::fmod(p.angle, 360.0) / 90.0) % 4 + 4) % 4) * 90;
    const QString font = " (effects (font (size 1.27 1.27))))";
    return "      (pin " + pinType(p.type) + ' ' + style + " (at " + xy(p.pos, false) + ' ' +
           QString::number(angle) + ") (length " + num(p.length) + ')' + (p.hidden ? " hide" : "") +
           " (name " + quoted(p.name.isEmpty() ? "~" : p.name) + font +
           " (number " + quoted(p.number) + font + ")\n";
}

QString layerName(int layer) {
    switch (layer) {
    case 1: return "F.Cu";
    case 2: return "B.Cu";
    case 3: return "F.SilkS";
    case 4: return "B.SilkS";
    case 5: return "F.Mask";
    case 6: return "B.Mask";
    case 7: return "F.Paste";
    case 8: return "B.Paste";
    case 9: return "F.Fab";
    case 10: return "B.Fab";
    case 11: return "Edge.Cuts";
    default: return "Dwgs.User";
    }
}

QString drawing(const Graphic &g, bool board) {
    const auto &ps = g.points;
    if (ps.isEmpty())
        return {};
    const QString a = xy(ps.front(), board);
    const QString layer = board ? " (layer " + quoted(layerName(g.layer)) + ')' : "";
    if (g.kind == "text") {
        const auto size = num(std::max(g.height, 0.05));
        const QString effects = " (effects (font (size " + size + ' ' + size + "))" +
            ((board && layerName(g.layer).startsWith("B.")) ? " (justify mirror)" : "") + ')';
        return (board ? "  (fp_text user " : "      (text ") + quoted(g.text) + " (at " + a + ' ' +
               num(g.angle) + ')' + layer + effects + ")\n";
    }
    if (ps.size() < 2)
        return {};
    const QString b = xy(ps.at(1), board);
    // Filled mask and paste polygons already describe the full aperture.
    // A nonzero outline would grow the opening by half its width on every side.
    const bool stencil = board && g.filled && g.layer >= 5 && g.layer <= 8;
    const QString stroke = " (stroke (width " + num(stencil ? 0.0 : std::max(g.width, 0.0)) +
        (board ? ") (type solid))" : ") (type default))");
    const QString fill = board ? (g.filled ? " (fill solid)" : " (fill none)") :
        (g.filled ? " (fill (type background))" : " (fill (type none))");
    auto shape = [&](const QString &kind, const QString &geometry, bool closed = true) {
        return (board ? "  (fp_" : "      (") + kind + ' ' + geometry + stroke +
               ((board && !closed) ? QString() : fill) + layer + ")\n";
    };
    if (g.kind == "circle") {
        const double radius = QLineF(ps[0], ps[1]).length();
        if (radius > 0)
            return shape("circle", "(center " + a + ") " +
                (board ? "(end " + b + ')' : "(radius " + num(radius) + ')'));
    } else if (g.kind == "rect") {
        return shape(board ? "rect" : "rectangle", "(start " + a + ") (end " + b + ')');
    } else if (g.kind == "arc" && ps.size() == 3) {
        return shape("arc", "(start " + a + ") (mid " + b + ") (end " + xy(ps[2], board) + ')', false);
    } else if (g.kind == "polyline" || g.kind == "polygon" || g.kind == "line") {
        if (board) {
            if (ps.size() > 2 && (g.filled || g.kind == "polygon"))
                return shape("poly", points(ps, true));
            QString s;
            for (int i = 1; i < ps.size(); ++i)
                if (ps[i - 1] != ps[i])
                    s += shape("line", "(start " + xy(ps[i - 1], true) + ") (end " + xy(ps[i], true) + ')', false);
            return s;
        }
        auto path = ps;
        if (g.kind == "polygon" && ps.front() != ps.back())
            path.append(ps.front());
        return shape("polyline", points(path, false));
    }
    return {};
}

QString symbol(const Part &p, const QString &lib) {
    QMap<int, QString> units;
    double top = 0, bottom = 0;
    for (const auto &g : p.symbolGraphics) {
        units[g.unit] += drawing(g, false);
        for (const auto &point : g.points) {
            top = std::max(top, point.y());
            bottom = std::min(bottom, point.y());
        }
    }
    for (const auto &pinData : p.pins) {
        units[pinData.unit] += pin(pinData);
        top = std::max(top, pinData.pos.y());
        bottom = std::min(bottom, pinData.pos.y());
    }

    QString s = "  (symbol " + quoted(p.key) + "\n    (in_bom yes) (on_board yes)\n";
    const QList<QPair<QString, QString>> fields{
        {"Reference", p.reference.isEmpty() ? "U" : p.reference}, {"Value", p.name},
        {"Footprint", lib + ':' + p.key}, {"Datasheet", p.datasheet}, {"Description", p.description},
        {"LCSC Part", p.id}, {"Manufacturer", p.brand}, {"Package", p.package}
    };
    for (int i = 0; i < fields.size(); ++i) {
        const auto &field = fields[i];
        const double y = i == 0 ? top + 2.54 : bottom - i * 2.54;
        s += "    (property " + quoted(field.first) + ' ' + quoted(field.second) + " (id " +
             QString::number(i) + ") (at 0 " + num(y) + " 0) (effects (font (size 1.27 1.27))" +
             (i < 2 ? "" : " hide") + "))\n";
    }
    for (auto it = units.cbegin(); it != units.cend(); ++it) {
        s += "    (symbol " + quoted(p.key + '_' + QString::number(it.key()) + "_1") +
             '\n' + it.value() + "    )\n";
    }
    return s + "  )\n";
}

QString pad(const Pad &p) {
    const bool hole = p.drillX > 0 || p.drillY > 0;
    if (!std::isfinite(p.pos.x()) || !std::isfinite(p.pos.y()) || !std::isfinite(p.angle) ||
        !std::isfinite(p.width) || !std::isfinite(p.height) || !std::isfinite(p.radius) ||
        !std::isfinite(p.drillX) || !std::isfinite(p.drillY))
        return {};
    if (p.width <= 0 || p.height <= 0 || (p.layer == 12 && !hole) ||
        (p.shape == "custom" && p.polygon.size() < 3))
        return {};
    QString shape = p.shape;
    if (shape == "circle" && std::abs(p.width - p.height) > 1e-6)
        shape = "oval";
    if (shape == "roundrect" && p.radius <= 0)
        shape = "rect";
    if (shape != "circle" && shape != "rect" && shape != "roundrect" && shape != "oval" && shape != "custom")
        return {};
    const QString type = !hole ? "smd" : p.plated ? "thru_hole" : "np_thru_hole";
    const QString side = p.layer == 2 ? "B" : "F";
    const QString paste = p.paste ? quoted(side + ".Paste") + ' ' : QString();
    const QString layers = hole ? "\"*.Cu\" \"*.Mask\"" :
        quoted(side + ".Cu") + ' ' + paste + quoted(side + ".Mask");
    // Custom pads use a small circular anchor. Their polygon defines the actual copper boundary.
    const auto anchor = num(std::min(p.width, p.height) * 0.01);
    QString s = "  (pad " + quoted(hole && !p.plated ? QString() : p.number) + ' ' + type + ' ' +
        shape + " (at " + xy(p.pos, true) + ' ' + num(p.angle) + ") (size " +
        (shape == "custom" ? anchor + ' ' + anchor : num(p.width) + ' ' + num(p.height)) + ')';
    if (hole) {
        const auto x = p.drillX > 0 ? p.drillX : p.drillY;
        const auto y = p.drillY > 0 ? p.drillY : x;
        s += " (drill " + (std::abs(x - y) < 1e-6 ? num(x) : "oval " + num(x) + ' ' + num(y)) + ')';
    }
    s += " (layers " + layers + ')';
    if (shape == "roundrect")
        s += " (roundrect_rratio " + num(std::min(0.5, p.radius / std::min(p.width, p.height))) + ')';
    if (shape == "custom")
        s += " (options (clearance outline) (anchor circle)) (primitives (gr_poly " +
             points(p.polygon, true) + " (width 0) (fill yes)))";
    return s + ")\n";
}

// Estimate a rectangular courtyard from the available pad and outline geometry.
// Leave room outside the largest extent and round away from the component.
struct Bounds {
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;

    void include(QPointF point, double dx = 0, double dy = 0) {
        left = std::min(left, point.x() - dx);
        right = std::max(right, point.x() + dx);
        top = std::min(top, -point.y() - dy);
        bottom = std::max(bottom, -point.y() + dy);
    }

    void include(const Graphic &g) {
        if (g.kind == "text" || g.layer == 13)
            return;
        if (g.kind == "circle" && g.points.size() >= 2) {
            const double r = QLineF(g.points[0], g.points[1]).length();
            include(g.points[0], r, r);
        } else {
            for (const auto &point : g.points)
                include(point);
            if (g.kind == "arc" && g.points.size() == 3) {
                const QPointF a = g.points[0], u = g.points[1] - a, v = g.points[2] - a;
                const auto side = [v](QPointF p) { return p.x() * v.y() - p.y() * v.x(); };
                const double det = 2 * side(u);
                if (det == 0) return;
                const double uu = QPointF::dotProduct(u, u), vv = QPointF::dotProduct(v, v);
                const auto center = a + QPointF(uu * v.y() - vv * u.y(), vv * u.x() - uu * v.x()) / det;
                const double r = QLineF(center, a).length();
                if (!std::isfinite(r)) return;
                // A cardinal extremum belongs to this arc iff it lies on the
                // same side of the start-end chord as the supplied middle point.
                for (const auto offset : {QPointF(r, 0), QPointF(-r, 0), QPointF(0, r), QPointF(0, -r)}) {
                    const auto point = center + offset;
                    if (side(point - a) * det > 0) include(point);
                }
            }
        }
    }

    QString courtyard(const Part &p, const QString &side) const {
        const auto package = p.package.toUpper();
        double gap = std::min(right - left, bottom - top) < 1.5 ? 0.15 : 0.25;
        if (package.contains("BGA") || package.contains("WLCSP"))
            gap = 1.0;
        else if (p.reference == "J" || p.reference == "Y" || package.contains("CONN") ||
                 package.contains("CRYSTAL") || package.contains("CAP-SMD"))
            gap = 0.5;
        const auto lower = [gap](double n) {return num(std::floor((n - gap) * 100) / 100);};
        const auto upper = [gap](double n) {return num(std::ceil((n + gap) * 100) / 100);};
        return "  (fp_rect (start " + lower(left) + ' ' + lower(top) + ") (end " + upper(right) +
               ' ' + upper(bottom) + ") (stroke (width 0.05) (type solid)) (fill none) (layer " +
               quoted(side + ".CrtYd") + "))\n";
    }
};

QString footprint(const Part &part, const QString &model) {
    if (part.pads.isEmpty())
        return {};
    bool through = false;
    bool front = false, back = false;
    Bounds bounds;
    QString body;
    for (const auto &p : part.pads) {
        const auto data = pad(p);
        if (data.isEmpty())
            return {};
        body += data;
        through |= p.plated && (p.drillX > 0 || p.drillY > 0);
        front |= p.layer == 1;
        back |= p.layer == 2;
        const double rad = qDegreesToRadians(p.angle);
        const double dx = (std::abs(std::cos(rad)) * p.width + std::abs(std::sin(rad)) * p.height) / 2;
        const double dy = (std::abs(std::sin(rad)) * p.width + std::abs(std::cos(rad)) * p.height) / 2;
        bounds.include(p.pos, dx, dy);
    }
    for (const auto &g : part.footprintGraphics) {
        const auto data = drawing(g, true);
        if (g.filled && data.isEmpty()) return {};
        body += data;
        bounds.include(g);
    }
    if (!(bounds.left <= bounds.right && bounds.top <= bounds.bottom) ||
        !std::isfinite(bounds.right - bounds.left) || !std::isfinite(bounds.bottom - bounds.top))
        return {};
    if (front || through || !back)
        body += bounds.courtyard(part, "F");
    if (back)
        body += bounds.courtyard(part, "B");
    const QString effects = " (effects (font (size 1 1) (thickness 0.15))))\n";
    QString s = "(footprint " + quoted(part.key) + " (version 20221018) (generator WaveTrace)\n"
        "  (layer \"F.Cu\")\n  (descr " + quoted(part.description) + ")\n  (tags " + quoted(part.id) +
        ")\n  (attr " + (through ? "through_hole" : "smd") + ")\n"
        "  (fp_text reference \"REF**\" (at 0 " + num(bounds.top - 1.25) + ") (layer \"F.SilkS\")" + effects +
        "  (fp_text value " + quoted(part.key) + " (at 0 " + num(bounds.bottom + 1.25) + ") (layer \"F.Fab\")" +
        effects + body;
    if (!model.isEmpty()) {
        auto xyz = [](double x, double y, double z) {return "(xyz " + num(x) + ' ' + num(y) + ' ' + num(z) + ')';};
        s += "  (model " + quoted(model) + " (offset " + xyz(part.x, part.y, part.z) +
             ") (scale (xyz 1 1 1)) (rotate " + xyz(part.rx, part.ry, -part.rz) + "))\n";
    }
    return s + ")\n";
}
} // namespace

QJsonObject writeKiCad(const Job &job, const QList<Part> &parts) {
    using namespace KiCad;
    if (!validName(job.library) || !QDir(job.output).isAbsolute() || !QDir(job.output).exists() ||
        QFileInfo(job.output).isSymLink() || QFileInfo(job.output).isJunction() ||
        (!job.symbol && !job.footprint && !job.model))
        return failure("KiCad 库名、输出目录或导出内容无效");

    const auto base = QDir(job.output).filePath(job.library);
    QByteArray symbols = libraryHeader();
    QSet<QString> names, models;
    QStringList warnings, failed;
    int success = 0;
    for (const auto &p : parts) {
        auto skip = [&](const QString &why) {
            warnings << p.id + " · " + why;
            failed << p.id;
        };
        const auto key = p.key.toCaseFolded();
        if (!validName(p.key) || names.contains(key)) {
            skip("元件名称无效或重复");
            continue;
        }
        if (job.symbol && p.pins.isEmpty() && p.symbolGraphics.isEmpty()) {
            skip("缺少符号数据");
            continue;
        }
        // KiCad pins can only face a cardinal direction. Silently snapping a
        // diagonal pin would disconnect its displayed endpoint from the body.
        if (job.symbol && std::any_of(p.pins.cbegin(), p.pins.cend(), [](const Pin &pin) {
                return !std::isfinite(pin.angle) || std::abs(std::remainder(pin.angle, 90.0)) > 1e-6;
            })) {
            skip("KiCad 不支持非直角引脚，请核对源符号");
            continue;
        }
        QString model;
        if (job.model && !p.step.isEmpty()) {
            model = p.modelName;
            if (!validName(model) || !model.endsWith(".step", Qt::CaseInsensitive) ||
                models.contains(model.toCaseFolded()))
                model = p.key + ".step";
            if (models.contains(model.toCaseFolded())) {
                skip("3D 模型文件名冲突");
                continue;
            }
        } else if (job.model) {
            if (!job.symbol && !job.footprint) {
                skip("未取得 STEP 模型");
                continue;
            }
            warnings << p.id + " · 未取得 STEP 模型";
        }
        if (job.footprint) {
            const auto fp = footprint(p, model.isEmpty() ? QString() : modelRef(job, model));
            if (fp.isEmpty()) {
                skip("缺少焊盘或焊盘几何数据不完整");
                continue;
            }
            if (!save(base + ".pretty/" + p.key + ".kicad_mod", fp.toUtf8()))
                return failure("无法写入 KiCad 封装 " + p.key);
        }
        if (!model.isEmpty()) {
            if (!save(base + ".3dshapes/" + model, p.step))
                return failure("无法写入 STEP 模型 " + model);
            models.insert(model.toCaseFolded());
        }
        if (job.symbol)
            symbols += symbol(p, job.library).toUtf8();
        names.insert(key);
        ++success;
    }
    if (success && job.symbol && !save(base + ".kicad_sym", symbols + ")\n"))
        return failure("无法写入 KiCad 符号库");
    return report(success, success ? "KiCad 导出完成" : "没有可导出的 KiCad 元件", warnings, failed);
}
} // namespace EdaCpp
