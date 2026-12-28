#pragma once

#include "types.h"

#include <QDateTime>
#include <QLineF>
#include <QXmlStreamWriter>
#include <QtMath>
#include <cmath>

// Capture Library XML. Geometry is expressed in tenths of the 100 mil pin grid.
// The coordinate origin is the top left of the symbol body, not a pin hot point.
// Format reference: https://github.com/Werni2A/OpenOrCadParser/tree/main/test/test_cases
namespace EdaCpp::Cadence {
using Attributes = QList<QPair<QString, QString>>;

inline QString cleanText(QString s) {
    for (auto &c : s)
        if (c.unicode() < 32 || c == QChar(0xfffe) || c == QChar(0xffff))
            c = ' ';
    return s;
}

inline int pinType(const QString &type) {
    const auto t = type.toUpper();
    if (t == "IN" || t == "INPUT") return 0;
    if (t == "BI" || t == "IO" || t == "BIDIRECTIONAL") return 1;
    if (t == "OUT" || t == "OUTPUT") return 2;
    if (t == "OC" || t == "OPEN_COLLECTOR") return 3;
    if (t == "TRI" || t == "TRISTATE") return 5;
    if (t == "OE" || t == "OPEN_EMITTER") return 6;
    if (t.startsWith("PWR") || t.startsWith("POWER")) return 7;
    return 4;
}

// Convert curved outlines to chords, with the arc's middle point deciding the sweep.
inline QList<QPointF> outline(const Graphic &g) {
    auto p = g.points;
    if (p.size() < 2) return {};
    if (g.kind == "rect")
        return {p[0], {p[1].x(), p[0].y()}, p[1], {p[0].x(), p[1].y()}, p[0]};
    if (g.kind == "polygon" && p.first() != p.last()) p.append(p.first());
    if (g.kind != "circle" && g.kind != "arc") return p;
    constexpr double tau = 6.283185307179586;
    QPointF center = p[0];
    double start = 0, sweep = tau;
    if (g.kind == "arc") {
        if (p.size() < 3) return p;
        const auto u = p[1] - p[0], v = p[2] - p[0];
        const double det = 2 * (u.x() * v.y() - u.y() * v.x());
        if (qAbs(det) < 1e-10) return p;
        const double uu = QPointF::dotProduct(u, u), vv = QPointF::dotProduct(v, v);
        center += QPointF(uu * v.y() - vv * u.y(), vv * u.x() - uu * v.x()) / det;
        auto angle = [&](QPointF point) { return qAtan2(point.y() - center.y(), point.x() - center.x()); };
        start = angle(p[0]);
        auto turn = [&](QPointF point) { return std::fmod(angle(point) - start + tau, tau); };
        sweep = turn(p[2]);
        if (turn(p[1]) > sweep) sweep -= tau;
    }
    const double radius = QLineF(center, p[1]).length();
    if (!std::isfinite(radius) || radius > 1e5) return p;
    int n = qBound(8, qCeil(qAbs(sweep) * qSqrt(radius / 0.04)), 256);
    QList<QPointF> curve;
    for (int i = 0; i <= n; ++i) {
        const double a = start + sweep * i / n;
        curve << center + QPointF(qCos(a), qSin(a)) * radius;
    }
    return curve;
}

class CaptureXml {
    QByteArray data;
    QXmlStreamWriter xml{&data};
    static constexpr int limit = 128 * 1024 * 1024;
    bool overflow = false;

    void def(const Attributes &attributes = {}) {
        xml.writeEmptyElement("Defn");
        for (const auto &a : attributes)
            xml.writeAttribute(a.first, cleanText(a.second));
    }
    void begin(const QString &name, const Attributes &attributes = {}) {
        xml.writeStartElement(name);
        def(attributes);
    }
    void end() { xml.writeEndElement(); }
    void leaf(const QString &name, const Attributes &a) {
        begin(name, a);
        end();
    }

    void defaults() {
        begin("DefaultValues");
        for (int i = 0; i < 24; ++i)
            leaf("DefaultFont", {{"index", QString::number(i)}, {"name","Arial"}, {"height","-9"},
                                 {"width","4"}, {"weight","400"}, {"charset","0"}, {"italic","0"},
                                 {"orientation","0"}, {"escapement","0"}});
        leaf("DefaultPageRec", {{"PinToPin","100"}, {"IsMetric","0"}, {"HorizontalLabelCount","5"},
                                {"HorizontalLabelWidth","100"}, {"HorizontalLabelIsAscending","0"},
                                {"HorizontalLabelIsChar","0"}, {"VerticalLabelCount","4"},
                                {"VerticalLabelWidth","100"}, {"VerticalLabelIsAscending","0"},
                                {"VerticalLabelIsChar","1"}, {"ANSIGridRefs","1"}, {"BorderDisplayed","1"},
                                {"BorderPrinted","1"}, {"GridRefDisplayed","1"}, {"GridRefPrinted","1"},
                                {"TitleBlockDisplayed","1"}, {"TitleBlockPrinted","1"}});
        leaf("DefaultPlacedInstIsPrimitive", {{"val","0"}});
        leaf("DefaultDrawnInstIsPrimitive", {{"val","0"}});
        for (int i = 1; i <= 8; ++i)
            leaf("DefaultPartFieldMapping", {{"index",QString::number(i)},
                 {"val",i == 8 ? "PCB Footprint" : QString("Field %1").arg(i)}});
        end();
    }

    void display(const QString &name, int y) {
        begin("SymbolDisplayProp", {{"locX","0"}, {"locY",QString::number(y)},
                    {"name",name}, {"rotation","0"}, {"textJustification","0"}});
        leaf("PropFont", {{"name","Arial"}, {"height","-9"}, {"width","4"}, {"weight","400"},
                     {"charset","0"}, {"italic","0"}, {"orientation","0"}, {"escapement","0"}});
        leaf("PropColor", {{"val","48"}});
        leaf("PropDispType", {{"val","1"}, {"ValueIfValueExist","0"}});
        end();
    }

    void unit(const Part &p, int unitNo) {
        struct Contact { const Pin *pin; QPointF body; QString index; };
        QList<Contact> pins;
        QList<QList<QPointF>> lines;
        QList<const Graphic *> text;
        int segments = 0;
        QPointF lo(1e9, 1e9), hi(-1e9, -1e9);
        auto include = [&](QPointF pt) {
            lo = QPointF(qMin(lo.x(),pt.x()), qMin(lo.y(),pt.y()));
            hi = QPointF(qMax(hi.x(),pt.x()), qMax(hi.y(),pt.y()));
        };
        for (const auto &pin : p.pins) {
            if (pin.unit != unitNo && pin.unit != 0) continue;
            const double a = qDegreesToRadians(pin.angle);
            QPointF end = pin.pos + QPointF(qCos(a), qSin(a)) * pin.length;
            include(end);
            pins.append({&pin, end, QString::number(pins.size())});
        }
        for (const auto &g : p.symbolGraphics) {
            if (g.unit != unitNo && g.unit != 0) continue;
            if (g.kind == "text" && !g.points.isEmpty() && !g.text.isEmpty()) {
                text << &g;
                continue;
            }
            const auto trace = outline(g);
            if (!trace.isEmpty()) {
                segments += trace.size();
                if (segments > 500000) { overflow = true; return; }
                for (auto pt : trace) include(pt);
                lines.append(trace);
            }
        }
        if (lo.x() > hi.x()) { lo = {-2.54,-2.54}; hi = {2.54,2.54}; }
        if (qAbs(hi.x() - lo.x()) < .001) { lo.rx() -= 2.54; hi.rx() += 2.54; }
        if (qAbs(hi.y() - lo.y()) < .001) { lo.ry() -= 2.54; hi.ry() += 2.54; }
        if (lines.isEmpty())
            lines.append({lo, {hi.x(),lo.y()}, hi, {lo.x(),hi.y()}, lo});
        auto x = [&](QPointF pt) { return QString::number(qRound((pt.x()-lo.x()) / .254)); };
        auto y = [&](QPointF pt) { return QString::number(qRound((hi.y()-pt.y()) / .254)); };
        const QString cell = p.units <= 1 ? p.key : p.key + "_" + QString::number(unitNo);
        begin("LibPart", {{"CellName",cell}});
        begin("NormalView", {{"suffix",".Normal"}});
        display("Part Reference", -14);
        display("Value", y(lo).toInt() + 4);
        for (const auto &meta : Attributes{{"LCSC",p.id},{"Manufacturer",p.brand},{"MPN",p.name},
                                         {"Datasheet",p.datasheet},{"Description",p.description}}) {
            if (!meta.second.isEmpty())
                leaf("SymbolUserProp", {{"name",meta.first},{"val",meta.second}});
        }
        leaf("SymbolColor", {{"val","48"}});
        leaf("SymbolBBox", {{"x1","0"},{"x2",x(hi)},{"y1","0"},{"y2",y(lo)}});
        leaf("IsPinNumbersVisible", {{"val","1"}});
        leaf("IsPinNamesRotated", {{"val","1"}});
        leaf("IsPinNamesVisible", {{"val","1"}});
        leaf("ContentsLibName", {{"name",""}});
        leaf("ContentsViewName", {{"name",""}});
        leaf("ContentsViewType", {{"type","0"}});
        leaf("PartValue", {{"name",p.name}});
        leaf("Reference", {{"name",p.reference}});
        for (const auto &line : lines) {
            auto a = line.first();
            for (qsizetype i = 1; i < line.size(); ++i) {
                if (data.size() > limit) { overflow = true; return; }
                const auto b = line[i];
                if (x(a) != x(b) || y(a) != y(b))
                    leaf("Line", {{"lineWidth","0"},{"lineStyle","0"},{"x1",x(a)},{"y1",y(a)},
                                  {"x2",x(b)},{"y2",y(b)}});
                a = b;
            }
        }
        for (const Graphic *g : text) {
            const auto pos = g->points.front();
            const int height = qBound(5, qRound(g->height / .254), 80);
            begin("CommentText", {{"name",g->text}, {"textJustification","0"},
                  {"locX",x(pos)}, {"locY",y(pos)}, {"x1",x(pos)}, {"y1",y(pos)},
                  {"x2",QString::number(x(pos).toInt() + height * g->text.size())},
                  {"y2",QString::number(y(pos).toInt() + height)}});
            leaf("TextFont", {{"name","Arial"}, {"height",QString::number(-height)}, {"width","0"},
                 {"weight","400"}, {"charset","0"}, {"italic","0"}, {"orientation","0"},
                 {"escapement","0"}});
            end();
        }
        for (const auto &contact : pins) {
            const Pin &pin = *contact.pin;
            leaf("SymbolPinScalar", {{"name",pin.name.isEmpty() ? pin.number : pin.name},
                {"position",contact.index},{"visible",pin.hidden ? "0" : "1"},
                {"type",QString::number(pinType(pin.type))},{"startX",x(contact.body)},
                {"startY",y(contact.body)},{"hotptX",x(pin.pos)},{"hotptY",y(pin.pos)}});
        }
        end();
        begin("PhysicalPart");
        for (const auto &contact : pins)
            leaf("PinNumber", {{"number",contact.pin->number},{"position",contact.index}});
        end();
        end();
    }

public:
    explicit CaptureXml(const QString &name) {
        xml.setAutoFormatting(true);
        xml.setAutoFormattingIndent(2);
        xml.writeStartDocument();
        begin("Lib", {{"name",name + ".olb"}});
        defaults();
    }
    bool package(const Part &part, const QString &footprint) {
        if (overflow) return false;
        begin("Package", {{"name",part.key}, {"pcbFootprint",footprint}, {"pcbLib",""},
              {"isHomogeneous",part.units > 1 ? "0" : "1"}, {"refdesPrefix",part.reference},
              {"alphabeticNumbering","2"}, {"timestamp",QString::number(QDateTime::currentSecsSinceEpoch())},
              {"timezone","0"}});
        for (int i = 1; i <= qMax(1,part.units); ++i) {
            unit(part, i);
            if (overflow || data.size() > limit) { overflow = true; return false; }
        }
        end();
        return true;
    }
    QByteArray finish() {
        end();
        xml.writeEndDocument();
        return xml.hasError() || overflow ? QByteArray{} : data;
    }
};
} // namespace EdaCpp::Cadence
