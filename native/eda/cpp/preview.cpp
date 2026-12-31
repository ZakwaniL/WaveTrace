#include "preview.h"

#include <QByteArrayView>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>
#include <cmath>
#include <cstring>

namespace EdaCpp {
namespace {
constexpr qsizetype maxReply = 22 * 1024 * 1024 - 4096;
constexpr int maxVertices = 600000, maxTriangles = 600000;

QJsonObject error(const QString &message) {
    return {{"ok", false}, {"message", message}};
}

QJsonArray point(QPointF p) {
    return {p.x(), p.y()};
}

QJsonArray points(const QList<QPointF> &list) {
    QJsonArray result;
    for (const auto &p : list) result.append(point(p));
    return result;
}

QJsonArray drawings(const QList<Graphic> &list) {
    QJsonArray result;
    for (const auto &g : list) {
        result.append(QJsonObject{{"kind", g.kind}, {"points", points(g.points)}, {"width", g.width},
                                  {"layer", g.layer}, {"unit", g.unit}, {"filled", g.filled}, {"text", g.text},
                                  {"angle", g.angle}, {"height", g.height}});
    }
    return result;
}

// OBJ never triggers external file or network reads. Only parse geometry and supplied
// material data. Both EasyEDA's inline materials and preloaded MTL + OBJ are accepted.
QByteArrayView token(QByteArrayView &line) {
    qsizetype end = 0;
    while (end < line.size() && line[end] != ' ' && line[end] != '\t') ++end;
    const auto word = line.first(end);
    line = line.sliced(end).trimmed();
    return word;
}

void appendWord(QByteArray &data, quint32 word) {
    word = qToLittleEndian(word);
    data.append(reinterpret_cast<const char *>(&word), sizeof word);
}

bool readVector(QByteArrayView values, float (&vec)[3]) {
    for (auto &number : vec) {
        bool ok;
        number = token(values).toFloat(&ok);
        if (!ok || !std::isfinite(number) || std::abs(number) > 1.e6f) return false;
    }
    return true;
}

QByteArray materialColor(QByteArrayView values) {
    float rgb[3];
    if (!readVector(values, rgb)) return {};
    QByteArray bytes;
    for (float value : rgb) bytes.append(char(qRound(255 * qBound(0.f, value, 1.f))));
    return bytes;
}

QString appendFace(QByteArrayView line, int vertexCount, QByteArray &indices, QByteArray &colors,
                   const QByteArray &color) {
    int first = 0, last = 0, count = 0;
    while (!line.isEmpty()) {
        auto field = token(line);
        // The vertex index precedes the optional texture and normal indices (v/vt/vn).
        const auto slash = field.indexOf('/');
        if (slash >= 0) field = field.first(slash);
        bool ok;
        int value = field.toInt(&ok);
        if (!ok || !value || value < -vertexCount || value > vertexCount) return "OBJ 顶点索引无效";
        const int index = value > 0 ? value - 1 : vertexCount + value;
        if (!count) first = index;
        if (count >= 2 && first != index && last != index && last != first) {
            if (indices.size() >= maxTriangles * 12) return "模型超过 60 万个三角面，无法预览";
            appendWord(indices, quint32(first));
            appendWord(indices, quint32(last));
            appendWord(indices, quint32(index));
            colors.append(color);
        }
        last = index;
        ++count;
    }
    return count >= 3 ? QString() : QString("OBJ 面片不完整");
}
} // namespace

QJsonObject previewGeometry(const Part &p, const QStringList &warnings) {
    if (p.pins.isEmpty() && p.pads.isEmpty() && p.symbolGraphics.isEmpty() && p.footprintGraphics.isEmpty())
        return error("没有可预览的元件图形");
    qsizetype pointCount = 0;
    for (const auto &pad : p.pads) pointCount += pad.polygon.size();
    for (const auto *group : {&p.symbolGraphics, &p.footprintGraphics})
        for (const auto &g : *group) pointCount += g.points.size();
    if (p.pins.size() > 10000 || p.pads.size() > 10000 || pointCount > 200000 ||
        p.symbolGraphics.size() + p.footprintGraphics.size() > 50000)
        return error("元件图形过于复杂，无法预览");

    QJsonArray pins, pads;
    for (const auto &pin : p.pins) {
        pins.append(QJsonObject{{"number", pin.number}, {"name", pin.name}, {"type", pin.type},
                                 {"pos", point(pin.pos)}, {"length", pin.length}, {"angle", pin.angle},
                                 {"unit", pin.unit}, {"inverted", pin.inverted}, {"clock", pin.clock},
                                 {"hidden", pin.hidden}});
    }
    for (const auto &pad : p.pads) {
        pads.append(QJsonObject{{"number", pad.number}, {"shape", pad.shape}, {"pos", point(pad.pos)},
                                 {"width", pad.width}, {"height", pad.height}, {"angle", pad.angle},
                                 {"drillX", pad.drillX}, {"drillY", pad.drillY}, {"radius", pad.radius},
                                 {"layer", pad.layer}, {"plated", pad.plated}, {"polygon", points(pad.polygon)},
                                 {"paste", pad.paste}});
    }
    const QJsonObject part{{"id", p.id}, {"name", p.name}, {"key", p.key}, {"brand", p.brand},
                           {"reference", p.reference}, {"description", p.description}, {"package", p.package},
                           {"units", p.units}, {"pins", pins}, {"pads", pads},
                           {"symbolGraphics", drawings(p.symbolGraphics)},
                           {"footprintGraphics", drawings(p.footprintGraphics)}};
    const QJsonObject reply{{"ok", true}, {"id", p.id}, {"part", part},
                            {"warnings", QJsonArray::fromStringList(warnings)}};
    if (QJsonDocument(reply).toJson(QJsonDocument::Compact).size() > maxReply)
        return error("元件图形数据过大，无法预览");
    return reply;
}

QJsonObject previewObj(const QByteArray &raw) {
    if (raw.size() > 48 * 1024 * 1024) return error("OBJ 模型超过 48 MiB，无法预览");
    if (raw.isEmpty() || raw.contains('\0')) return error("OBJ 模型为空或格式错误");

    QByteArray positions, indices, colors, material;
    QHash<QByteArray, QByteArray> palette;
    const auto neutral = QByteArray::fromHex("95a1b5");
    QByteArray color = neutral;
    qsizetype offset = raw.startsWith("\xef\xbb\xbf") ? 3 : 0;
    while (offset < raw.size()) {
        auto end = raw.indexOf('\n', offset);
        if (end < 0) end = raw.size();
        if (end - offset > 65536) return error("OBJ 模型记录过长");
        auto line = QByteArrayView(raw).sliced(offset, end - offset);
        offset = end + 1;
        const auto comment = line.indexOf('#');
        if (comment >= 0) line = line.first(comment);
        line = line.trimmed();
        if (line.isEmpty()) continue;
        const auto key = token(line);
        if (key == "v") {
            if (positions.size() >= maxVertices * 12) return error("模型超过 60 万个顶点，无法预览");
            float xyz[3];
            if (!readVector(line, xyz)) return error("OBJ 顶点坐标无效");
            for (float value : xyz) {
                quint32 bits;
                static_assert(sizeof value == sizeof bits);
                std::memcpy(&bits, &value, sizeof bits);
                appendWord(positions, bits);
            }
        } else if (key == "f") {
            const auto reason = appendFace(line, int(positions.size() / 12), indices, colors, color);
            if (!reason.isEmpty()) return error(reason);
        } else if (key == "newmtl" || key == "usemtl") {
            if (line.size() > 256) return error("OBJ 材质名称过长");
            if (key == "newmtl") material = line.toByteArray();
            else color = palette.value(line.toByteArray(), neutral);
        } else if (key == "endmtl") {
            material.clear();
        } else if (!material.isEmpty() && (key == "Kd" || (key == "Ka" && !palette.contains(material)))) {
            if (palette.size() >= 4096 && !palette.contains(material)) return error("OBJ 材质过多");
            const auto rgb = materialColor(line);
            if (!rgb.isEmpty()) palette.insert(material, rgb);
        }
    }
    if (indices.isEmpty()) return error("OBJ 中没有可显示的三角面");
    const auto bytes = positions.size() + indices.size() + colors.size();
    if ((bytes + 2) / 3 * 4 > maxReply) return error("模型数据过大，无法预览");
    const QJsonObject mesh{{"positions", QString::fromLatin1(positions.toBase64())},
                           {"indices", QString::fromLatin1(indices.toBase64())},
                           {"colors", QString::fromLatin1(colors.toBase64())},
                           {"triangles", int(indices.size() / 12)}};
    return {{"ok", true}, {"mesh", mesh}};
}
} // namespace EdaCpp
