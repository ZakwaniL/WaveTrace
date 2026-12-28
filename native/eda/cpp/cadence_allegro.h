#pragma once

#include "cadence_capture.h"
#include <QHash>
#include <QRegularExpression>
#include <QSet>

// The SKILL source uses fixed commands. Only decimal geometry, unique pad names
// and validated pin identifiers enter it. Never interpolate metadata or paths.
namespace EdaCpp::Cadence {

inline QString decimal(double v) { return QString::number(v, 'f', 5); }
inline QString point(QPointF p) {
    return "list(" + decimal(p.x()) + " " + decimal(p.y()) + ")";
}

inline QString padGeometry(const Pad &pad) {
    const bool through = pad.drillX > 0;
    QString shape = "RECTANGLE";
    if (pad.shape == "circle" || (pad.shape == "oval" && qAbs(pad.width - pad.height) < 1e-5))
        shape = "CIRCLE";
    else if (pad.shape == "oval")
        shape = pad.width > pad.height ? "OBLONG_X" : "OBLONG_Y";
    QString drill = "nil";
    if (through) {
        const double y = pad.drillY > 0 ? pad.drillY : pad.drillX;
        const double diameter = qMin(pad.drillX, y);
        drill = "make_axlPadStackDrill(?drillDiameter " + decimal(diameter)
              + " ?plating '" + (pad.plated ? "PLATED" : "NON_PLATED")
              + " ?figure 'CIRCLE ?figureSize " + point({diameter, diameter});
        if (qAbs(y - pad.drillX) > 1e-5)
            drill += " ?holeType 'OVAL_SLOT ?slotSize " + point({pad.drillX, y});
        drill += ")";
    }
    QStringList layers;
    if (through) layers = {"TOP","DEFAULT INTERNAL","BOTTOM","SOLDERMASK_TOP","SOLDERMASK_BOTTOM"};
    else if (pad.layer == 2) layers = {"BOTTOM","SOLDERMASK_BOTTOM","PASTEMASK_BOTTOM"};
    else layers = {"TOP","SOLDERMASK_TOP","PASTEMASK_TOP"};
    QString geometry = drill + " list(\n";
    for (const auto &layer : layers) {
        if (!pad.paste && layer.startsWith("PASTEMASK")) continue;
        const bool copper = !layer.contains("MASK");
        // No copper on unplated holes. Mask and paste openings are 1:1.
        geometry += "    make_axlPadStackPad(?layer \"" + layer + "\" ?type 'REGULAR ?figure '";
        geometry += (through && !pad.plated && copper ? "NULL" : shape);
        geometry += " ?figureSize " + point({pad.width, pad.height}) + ")\n";
    }
    return geometry + "  )";
}

inline QString artLayer(int layer) {
    switch (layer) {
        case 3: return "SILKSCREEN_TOP";
        case 4: return "SILKSCREEN_BOTTOM";
        case 9: return "ASSEMBLY_TOP";
        case 10: return "ASSEMBLY_BOTTOM";
        default: return {};
    }
}

struct Package {
    QString script, skill, error, stencil;
    QStringList stacks;
    bool squareCorners = false;
};

inline Package packageSource(const Part &part, const QString &name) {
    Package pkg;
    if (part.pads.isEmpty()) {
        pkg.error = "无焊盘数据";
        return pkg;
    }
    static const QRegularExpression number(R"(\A[A-Za-z0-9_.+-]{1,31}\z)");
    QHash<QString, QString> byGeometry;
    QSet<QString> assigned;
    double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
    auto include = [&](const QPointF &p) {
        minX = qMin(minX, p.x()); minY = qMin(minY, p.y());
        maxX = qMax(maxX, p.x()); maxY = qMax(maxY, p.y());
    };
    QString out = "let((pinLabel caption completion)\n"
                  "  unless(axlDBChangeDesignUnits(\"millimeters\" 4) error(\"Check units\"))\n"
                  "  caption = make_axlTextOrientation(?textBlock \"1\" ?justify \"center\")\n";
    auto required = [&](const QString &call) {
        out += "  unless(" + call + " error(\"Package operation failed\"))\n";
    };
    for (const auto &pad : part.pads) {
        if (!std::isfinite(pad.angle) || !std::isfinite(pad.pos.x()) || !std::isfinite(pad.pos.y())
                || !(pad.width > 0 && pad.width < 1e4 && pad.height > 0 && pad.height < 1e4)
                || !(pad.drillX >= 0 && pad.drillY >= 0) || (pad.layer == 12 && !pad.drillX)) {
            pkg.error = "焊盘尺寸或钻孔数据不完整";
            return pkg;
        }
        if (pad.shape != "circle" && pad.shape != "rect" && pad.shape != "oval" && pad.shape != "roundrect") {
            pkg.error = "含异形焊盘，未用外接矩形替代，请在 Allegro 中单独处理";
            return pkg;
        }
        if (!pad.number.isEmpty() || pad.plated) {
            if (!number.match(pad.number).hasMatch() || assigned.contains(pad.number.toUpper())) {
                pkg.error = "焊盘编号含有无效字符、留空或重复，无法安全生成引脚";
                return pkg;
            }
            assigned.insert(pad.number.toUpper());
        }
        pkg.squareCorners |= pad.shape == "roundrect";
        const auto geometry = padGeometry(pad);
        if (!byGeometry.contains(geometry)) {
            const auto stack = name.left(24) + "_P" + QString::number(byGeometry.size()+1);
            byGeometry.insert(geometry, stack);
            pkg.stacks << stack;
            required("axlDBCreatePadStack(\"" + stack + "\" " + geometry + " t)");
            required("axlPadstackToDisk(\"" + stack + "\")");
        }
        out += "  pinLabel = make_axlPinText(?number \"" + pad.number + "\" ?offset 0:0 ?text caption)\n";
        required("axlDBCreatePin(\"" + byGeometry.value(geometry) + "\" " + point(pad.pos)
                 + " pinLabel " + decimal(pad.angle) + ")");
        const auto a = qDegreesToRadians(pad.angle);
        const double c = qAbs(qCos(a)), s = qAbs(qSin(a));
        const QPointF extent{(pad.width*c + pad.height*s)/2, (pad.width*s + pad.height*c)/2};
        include(pad.pos - extent);
        include(pad.pos + extent);
        if (out.size() > 16 * 1024 * 1024) {
            pkg.error = "焊盘脚本超过 16 MiB";
            return pkg;
        }
    }
    for (const auto &graphic : part.footprintGraphics) {
        // A split paste opening is not silkscreen, nor a full-pad aperture.
        // Keep its independent geometry in a planar DXF for manual mapping.
        if (graphic.layer == 7 || graphic.layer == 8) {
            const auto pts = outline(graphic);
            if (pts.size() < 2) continue;
            if (pkg.stencil.isEmpty())
                pkg.stencil = "0\nSECTION\n2\nHEADER\n9\n$ACADVER\n1\nAC1015\n"
                              "9\n$INSUNITS\n70\n4\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n";
            const QString side = graphic.layer == 7 ? "PASTEMASK_TOP" : "PASTEMASK_BOTTOM";
            const bool closed = graphic.filled || pts.first() == pts.last();
            const int count = int(pts.size()) - (pts.first() == pts.last() ? 1 : 0);
            pkg.stencil += "0\nLWPOLYLINE\n100\nAcDbEntity\n8\n" + side +
                           "\n100\nAcDbPolyline\n90\n" + QString::number(count) +
                           "\n70\n" + (closed ? "1\n" : "0\n");
            for (int i = 0; i < count; ++i)
                pkg.stencil += "10\n" + decimal(pts[i].x()) + "\n20\n" + decimal(pts[i].y()) + "\n";
            if (pkg.stencil.size() > 16 * 1024 * 1024) {
                pkg.error = "钢网开窗图形超过 16 MiB";
                return pkg;
            }
            continue;
        }
        const QString layer = artLayer(graphic.layer);
        if (layer.isEmpty()) continue;
        QStringList vertices;
        for (auto pt : outline(graphic)) {
            if (!std::isfinite(pt.x()) || !std::isfinite(pt.y())) continue;
            const auto p = point(pt);
            if (!vertices.isEmpty() && vertices.last() == p) continue;
            vertices << p;
            include(pt);
        }
        if (vertices.size() > 1)
            required("axlDBCreateLine(list(" + vertices.join(' ') + ") "
                + decimal(qMax(0.01, graphic.width)) + " \"PACKAGE GEOMETRY/" + layer + "\")");
        if (out.size() > 16 * 1024 * 1024) {
            pkg.error = "封装脚本超过 16 MiB";
            return pkg;
        }
    }
    required("axlDBCreateRectangle(list(" + point({minX-.1, minY-.1}) + " " + point({maxX+.1,maxY+.1})
                + ") t \"PACKAGE GEOMETRY/PLACE_BOUND_TOP\")");
    required("axlDBCreateText(\"REF**\" " + point({(maxX+minX)/2,maxY+1.3})
                + " caption \"REF DES/SILKSCREEN_TOP\")");
    required("axlDBCreateText(\"REF**\" 0:0 caption \"REF DES/ASSEMBLY_TOP\")");
    out += "  completion = outfile(\"geometry.ok\")\n"
           "  fprintf(completion \"ok\")\n"
           "  close(completion)\n)\n";
    if (!pkg.stencil.isEmpty()) pkg.stencil += "0\nENDSEC\n0\nEOF\n";
    pkg.skill = out;
    pkg.script = "setwindow pcb\nnew\nnewdrawfillin \"" + name + ".dra\" \"Package Symbol\"\n"
                 "skill load(\"geometry.il\")\n"
                 "save\ncreate symbol\nfillin \"" + name + "\"\nexit\n";
    return pkg;
}

} // namespace EdaCpp::Cadence
