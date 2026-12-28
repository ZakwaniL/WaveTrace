#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QString>
#include <QStringList>

namespace EdaCpp {
#ifdef Q_OS_WIN
inline constexpr bool hasAltium = true;
#else
inline constexpr bool hasAltium = false;
#endif
inline constexpr char altiumUnavailable[] = "Altium SchLib / PcbLib 读写需要 Windows 版，请改用 KiCad 元件库";

// All geometry uses millimetres, X right and Y up, positive angles counterclockwise.
// A pin starts at its connection point and points toward the symbol body.
struct Pin {
    QString number, name, type; // IN, OUT, BI, PWR, PASSIVE, etc.
    QPointF pos;
    double length = 2.54, angle = 0;
    int unit = 1;
    bool inverted = false, clock = false, hidden = false;
};
struct Pad {
    QString number, shape; // rect, roundrect, circle, oval, custom
    QPointF pos;
    double width = 0, height = 0, angle = 0;
    double drillX = 0, drillY = 0, radius = 0; // absolute radius, not ratio
    int layer = 1; // 1 front, 2 back, 12 through
    bool plated = true;
    QList<QPointF> polygon; // custom shape in unrotated local pad coordinates
    bool paste = true; // false when the stencil opening is defined by a separate shape
};
struct Graphic {
    QString kind; // line, rect, circle, arc, polyline, polygon, text
    // rect: opposite corners, circle: center and edge, arc: start, middle, end
    QList<QPointF> points;
    double width = 0.15;
    int layer = 0, unit = 1; // 0 symbol, 3/4 silk, 9/10 assembly, 11 edge, 13 doc
    bool filled = false;
    QString text;
    double angle = 0, height = 1.27;
};
struct Part {
    QString id, name, brand, package, description, datasheet;
    QString key; // safe unique library name e.g. RP2040_C2040
    QString reference = "U";
    QList<Pin> pins;
    QList<Pad> pads;
    QList<Graphic> symbolGraphics, footprintGraphics;
    int units = 1;
    QByteArray step; // original STEP bytes, empty if unavailable
    QString modelName; // safe filename including .step
    double x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0; // mm and degrees
};
struct Job {
    QString output, library, cadenceRoot; // absolute new output directory
    bool symbol = true, footprint = true, model = true, merge = true, english = false;
};

// Return {ok:bool, message:string, success:int, [warnings:string[]], [failed:string[]]}.
// inspect also returns items, total, models matching the existing UI JSON interface.
QJsonObject writeAltium(const Job &, const QList<Part> &);
QJsonObject inspectAltium(const QString &path);
QJsonObject mergeAltium(const Job &, const QString &inputDir);
QJsonObject writeKiCad(const Job &, const QList<Part> &);
QJsonObject inspectKiCad(const QString &path);
QJsonObject mergeKiCad(const Job &, const QString &inputDir);
QJsonObject writeCadence(const Job &, const QList<Part> &);
bool cadenceAvailable(const QString &root);
} // namespace EdaCpp
