// Binary Altium component libraries in Microsoft Compound File storage.
// Integers, floating-point values and record lengths on disk are little-endian.
#include "types.h"
#include "append.h"

#ifndef Q_OS_WIN
namespace EdaCpp {
namespace {
QJsonObject unsupported() {
    return {{"ok", false}, {"success", 0}, {"message", altiumUnavailable}};
}
}
QJsonObject writeAltium(const Job &, const QList<Part> &) { return unsupported(); }
QJsonObject inspectAltium(const QString &) { return unsupported(); }
QJsonObject mergeAltium(const Job &, const QString &) { return unsupported(); }
bool Append::embeddedModels(const QString &) { throw QString::fromUtf8(altiumUnavailable); }
bool Append::altium(const QString &, const QString &, const QString &) { throw QString::fromUtf8(altiumUnavailable); }
} // namespace EdaCpp
#else
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineF>
#include <QMap>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <QtMath>

#include <cmath>
#include <cstring>
#include <memory>
#include <windows.h>
#include <objbase.h>

namespace EdaCpp {
namespace {
using Bytes = QByteArray;
using Streams = QMap<QString, Bytes>;
using Fields = QMap<QString, QString>;
constexpr qint64 maxLibrarySize = 256 * 1024 * 1024;
constexpr int maxEntries = 40000;

[[noreturn]] void fail(const QString &s) { throw s; }
QJsonObject failure(const QString &s) { return {{"ok", false}, {"message", s}, {"success", 0}}; }

template<typename T>
struct Com {
    T *p = nullptr;
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    ~Com() { if (p) p->Release(); }
    T *operator->() const { return p; }
};
void check(HRESULT result) {
    if (FAILED(result))
        fail(QString("读写 Altium 复合文件失败 (0x%1)").arg(quint32(result), 8, 16, QChar('0')));
}

void readTree(IStorage *tree, const QString &dir, Streams &files, qint64 &budget, int &entries, int depth) {
    if (depth > 8) fail("Altium 目录嵌套过深");
    Com<IEnumSTATSTG> it;
    check(tree->EnumElements(0, nullptr, 0, &it.p));
    STATSTG stat{};
    while (true) {
        const auto status = it->Next(1, &stat, nullptr);
        check(status);
        if (status != S_OK) break;
        std::unique_ptr<OLECHAR, decltype(&CoTaskMemFree)> name(stat.pwcsName, CoTaskMemFree);
        const auto section = QString::fromWCharArray(name.get());
        if (++entries > maxEntries || section.isEmpty() || section.contains('/') || section.contains('\\'))
            fail("Altium 数量或目录名无效");
        const auto path = dir + section;
        constexpr DWORD mode = STGM_READ | STGM_SHARE_EXCLUSIVE;
        if (stat.type == STGTY_STORAGE) {
            Com<IStorage> nested;
            check(tree->OpenStorage(name.get(), nullptr, mode, nullptr, 0, &nested.p));
            readTree(nested.p, path + "/", files, budget, entries, depth + 1);
        } else if (stat.type == STGTY_STREAM) {
            if (stat.cbSize.QuadPart > quint64(budget)) fail("Altium 库数据超过 256 MiB");
            const auto n = stat.cbSize.LowPart;
            budget -= n;
            Com<IStream> stream;
            check(tree->OpenStream(name.get(), nullptr, mode, 0, &stream.p));
            Bytes data(n, Qt::Uninitialized);
            ULONG actual = 0;
            if (n) check(stream->Read(data.data(), n, &actual));
            if (actual != n) fail("Altium 文件未完整读取");
            files.insert(path, std::move(data));
        } else {
            fail("Altium 库包含不支持的存储项");
        }
    }
}

Streams readFile(const QString &path) {
    if (!QFileInfo(path).isFile() || QFileInfo(path).size() > maxLibrarySize)
        fail("请选择不超过 256 MiB 的 Altium 元件库");
    const auto full = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    Com<IStorage> root;
    check(StgOpenStorage(full.c_str(), nullptr, STGM_READ | STGM_SHARE_DENY_WRITE, nullptr, 0, &root.p));
    Streams files;
    qint64 budget = maxLibrarySize;
    int entries = 0;
    readTree(root.p, {}, files, budget, entries, 0);
    return files;
}

void writeTree(IStorage *root, const QString &dir, const Streams &streams) {
    constexpr DWORD mode = STGM_WRITE | STGM_SHARE_EXCLUSIVE;
    QSet<QString> done;
    for (auto it = streams.lowerBound(dir); it != streams.cend() && it.key().startsWith(dir); ++it) {
        const auto path = it.key().mid(dir.size());
        const auto name = path.section('/', 0, 0);
        const auto wide = name.toStdWString();
        if (path.contains('/')) {
            if (done.contains(name)) continue;
            done.insert(name);
            Com<IStorage> storage;
            check(root->CreateStorage(wide.c_str(), mode, 0, 0, &storage.p));
            writeTree(storage.p, dir + name + "/", streams);
        } else {
            Com<IStream> stream;
            check(root->CreateStream(wide.c_str(), mode, 0, 0, &stream.p));
            ULONG actual = 0;
            const auto &bytes = it.value();
            if (!bytes.isEmpty()) check(stream->Write(bytes.data(), ULONG(bytes.size()), &actual));
            if (actual != bytes.size()) fail("无法完整写入元件库，请检查磁盘空间");
        }
    }
    check(root->Commit(STGC_DEFAULT));
}

void saveFile(const QString &path, const Streams &streams) {
    if (streams.size() > maxEntries) fail("库条目过多，请拆分导出");
    qint64 size = 0;
    for (const auto &data : streams) size += data.size();
    if (size > maxLibrarySize) fail("库数据超出 256 MiB，请分批导出");
    const auto wide = QDir::toNativeSeparators(path).toStdWString();
    {
        Com<IStorage> root;
        check(StgCreateDocfile(wide.c_str(), STGM_WRITE | STGM_SHARE_EXCLUSIVE | STGM_FAILIFTHERE, 0, &root.p));
        writeTree(root.p, {}, streams);
    }
    // Compare each logical stream, independent of sector layout and padding.
    if (readFile(path) != streams) fail("Altium 复合文件回读校验失败");
}

Bytes le32(qint32 n) {
    Bytes b(4, Qt::Uninitialized);
    qToLittleEndian(n, b.data());
    return b;
}
Bytes le16(qint16 n) {
    Bytes b(2, Qt::Uninitialized);
    qToLittleEndian(n, b.data());
    return b;
}
Bytes real64(double n) {
    static_assert(sizeof(double) == 8);
    quint64 bits = 0;
    std::memcpy(&bits, &n, sizeof(bits));
    Bytes b(8, Qt::Uninitialized);
    qToLittleEndian(bits, b.data());
    return b;
}
quint32 number(const Bytes &b, qsizetype pos = 0) {
    if (pos < 0 || pos > b.size() - 4) fail("Altium 数据段不完整");
    return qFromLittleEndian<quint32>(b.constData() + pos);
}
Bytes block(const Bytes &value, int flags = 0) {
    if (value.size() > 0xffffff) fail("Altium 单条记录过长");
    return le32(int(value.size()) | (flags << 24)) + value;
}
Bytes dataBlock(const QString &s) { return block(s.toUtf8() + '\0'); }
Bytes shortString(const QString &s) {
    const Bytes raw = s.toUtf8();
    if (raw.size() > 255) fail("Altium 短文本超出 255 字节");
    return Bytes(1, char(raw.size())) + raw;
}
Bytes next(const Bytes &data, qsizetype &pos, int *flags = nullptr) {
    const auto prefix = number(data, pos);
    pos += 4;
    const qsizetype len = prefix & 0xffffff;
    if (flags) *flags = int(prefix >> 24);
    if (len > data.size() - pos) fail("Altium 数据段长度无效");
    pos += len;
    return data.mid(pos - len, len);
}
QString clean(QString s) {
    static const QRegularExpression control("[\\x00-\\x1f|]");
    return s.replace(control, " ").trimmed();
}
QString prop(const QString &key, const QString &s) {
    const auto text = clean(s);
    QString fallback;
    for (const QChar c : text) {
        if (c.unicode() > 127) fallback += "&#" + QString::number(c.unicode()) + ";";
        else fallback += c;
    }
    QString result = "|" + key + "=" + fallback;
    if (fallback != text) result += "|%UTF8%" + key + "=" + text;
    return result;
}
Fields fields(const Bytes &data) {
    Fields props;
    Fields utf;
    if (data.size() > 8 * 1024 * 1024 || data.count('|') > 100000)
        fail("Altium 属性表过大");
    for (const auto &token : data.split('|')) {
        const auto eq = token.indexOf('=');
        if (eq < 1) continue;
        const auto key = QString::fromLatin1(token.first(eq)).toUpper();
        auto text = token.mid(eq + 1);
        if (text.endsWith('\0')) text.chop(1);
        if (key.startsWith("%UTF8%")) utf[key.mid(6)] = QString::fromUtf8(text);
        else props[key] = text.isValidUtf8() ? QString::fromUtf8(text) : QString::fromLocal8Bit(text);
    }
    props.insert(utf);
    return props;
}

QString token() {
    QString id;
    for (int i = 0; i < 8; ++i) id += QChar('A' + QRandomGenerator::global()->bounded(26));
    return "|UNIQUEID=" + id;
}
QString componentName(const Part &part) {
    // Compound storage keys are case-insensitive and limited to 31 UTF-16 units.
    auto name = part.key;
    name.replace(QRegularExpression("[^a-zA-Z0-9_.+-]"), "_");
    if (!name.endsWith("_" + part.id, Qt::CaseInsensitive)) name += "_" + part.id;
    if (name.size() > 31) name = name.left(30 - part.id.size()) + "_" + part.id;
    if (name.isEmpty() || name.size() > 31) fail("Altium 元件名称无效");
    return name;
}


int sch(double mm) {
    // Altium schematic coordinates use 10 mil units.
    const auto value = mm / 0.254;
    if (!std::isfinite(value) || qAbs(value) > 32767) fail("原理图坐标超出 Altium 范围");
    return qRound(value);
}
QString position(const QString &prefix, const QPointF &point) {
    return "|" + prefix + ".X=" + QString::number(sch(point.x())) +
           "|" + prefix + ".Y=" + QString::number(sch(point.y()));
}
int quarter(double angle) { return (qRound(angle / 90.) % 4 + 4) % 4; }

struct Circle {
    QPointF center;
    double radius = 0, start = 0, end = 360;
};
Circle circleFor(const Graphic &g) {
    if (g.points.size() < 2) return {};
    const auto a = g.points[0];
    const auto u = g.points[1] - a;
    if (g.kind == "circle")
        return {a, std::hypot(u.x(), u.y())};
    if (g.points.size() != 3) return {};
    const auto v = g.points[2] - a;
    const double det = 2 * (u.x() * v.y() - v.x() * u.y());
    if (qAbs(det) < 1e-10) return {};
    const double d1 = QPointF::dotProduct(u, u), d2 = QPointF::dotProduct(v, v);
    const QPointF center = a + QPointF(d1 * v.y() - d2 * u.y(), d2 * u.x() - d1 * v.x()) / det;
    auto angle = [center](QPointF p) {
        p -= center;
        return std::fmod(qRadiansToDegrees(std::atan2(p.y(), p.x())) + 360., 360.);
    };
    double start = angle(a), end = angle(g.points[2]);
    if (det < 0) std::swap(start, end);
    return {center, QLineF(a, center).length(), start, end};
}

Bytes drawSymbol(const Graphic &g) {
    const auto &points = g.points;
    if (points.isEmpty()) return {};
    QString common = "|ISNOTACCESIBLE=T|OWNERPARTID=" + QString::number(g.unit) +
                     "|LINEWIDTH=1|COLOR=8388608|AREACOLOR=11599871" + token();
    if (g.filled) common += "|ISSOLID=T";
    if (g.kind == "text") {
        return dataBlock("|RECORD=4" + common + position("LOCATION", points.first()) +
                         "|FONTID=1|ORIENTATION=" + QString::number(quarter(g.angle)) + prop("TEXT", g.text));
    }
    if (points.size() < 2) return {};
    if (g.kind == "rect")
        return dataBlock("|RECORD=14" + common + position("LOCATION", points.first()) +
                         position("CORNER", points.last()));
    if (g.kind == "arc" || g.kind == "circle") {
        const auto c = circleFor(g);
        if (c.radius > 0) {
            const auto r = QString::number(qMax(1, sch(c.radius)));
            const auto spec = g.kind == "circle" ? "|RECORD=8" : "|RECORD=12";
            return dataBlock(spec + common + position("LOCATION", c.center) + "|RADIUS=" + r +
                             "|SECONDARYRADIUS=" + r + "|STARTANGLE=" + QString::number(c.start) +
                             "|ENDANGLE=" + QString::number(c.end));
        }
    }
    QString record = (g.filled ? "|RECORD=7" : "|RECORD=6") + common +
                     "|LOCATIONCOUNT=" + QString::number(points.size());
    for (qsizetype i = 0; i < points.size(); ++i) {
        const auto n = QString::number(i + 1);
        record += "|X" + n + "=" + QString::number(sch(points[i].x())) +
                  "|Y" + n + "=" + QString::number(sch(points[i].y()));
    }
    return dataBlock(record);
}

// The binary pin record stores the body end and the direction pointing OUT.
Bytes pinRecord(const Pin &pin) {
    static const QMap<QString, int> electrical{
        {"IN",0}, {"INPUT",0}, {"BI",1}, {"BIDIRECTIONAL",1}, {"IO",1},
        {"OUT",2}, {"OUTPUT",2}, {"OPEN_COLLECTOR",3}, {"PASSIVE",4},
        {"HIZ",5}, {"OPEN_EMITTER",6}, {"PWR",7}, {"POWER",7}
    };
    const auto direction = quarter(pin.angle);
    if (qAbs(std::remainder(pin.angle, 90.)) > 0.01)
        fail("Altium 只支持水平或垂直引脚");
    static const QPointF vectors[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    const auto inner = pin.pos + vectors[direction] * pin.length;
    int flags = (direction + 2) % 4;
    if (!pin.name.isEmpty()) flags |= 8;
    if (!pin.number.isEmpty()) flags |= 16;
    if (pin.hidden) flags |= 4;
    Bytes payload = le32(2) + '\0' + le16(qint16(pin.unit)) + '\0';
    payload += char(pin.clock ? 3 : 0);
    payload += char(pin.inverted ? 1 : 0);
    payload += Bytes(4, '\0');
    payload += char(electrical.value(pin.type.toUpper(), 4));
    payload += char(flags);
    payload += le16(qint16(sch(pin.length))) + le16(qint16(sch(inner.x()))) + le16(qint16(sch(inner.y())));
    payload += le32(8388608) + shortString(clean(pin.name)) + shortString(clean(pin.number)) + Bytes(3, '\0');
    return block(payload, 1);
}

Bytes schematic(const Part &part, const QString &key, const QString &pcbName) {
    Bytes data = dataBlock("|RECORD=1" + prop("LIBREFERENCE", key) + prop("COMPONENTDESCRIPTION", part.description) +
        "|PARTCOUNT=" + QString::number(part.units + 1) +
        "|OWNERPARTID=-1|DISPLAYMODECOUNT=1|CURRENTPARTID=1|LIBRARYPATH=*|SOURCELIBRARYNAME=*"
        "|COLOR=128|AREACOLOR=11599871|PARTIDLOCKED=T|DESIGNITEMID=" + key +
        "|ALLPINCOUNT=" + QString::number(part.pins.size()) + token());
    int left = 0, top = 0, bottom = 0;
    for (const auto &g : part.symbolGraphics) {
        data += drawSymbol(g);
        for (const auto &v : g.points) {
            left = qMin(left, sch(v.x()));
            top = qMax(top, sch(v.y()));
            bottom = qMin(bottom, sch(v.y()));
        }
    }
    for (const auto &p : part.pins) data += pinRecord(p);

    auto attribute = [&](const QString &name, const QString &s, bool visible = false) {
        if (s.isEmpty()) return;
        const QString kind = name == "Designator" ? "|RECORD=34|READONLYSTATE=1" : "|RECORD=41";
        const QString extra = visible
            ? "|LOCATION.X=" + QString::number(left) + "|LOCATION.Y=" +
              QString::number(name == "Designator" ? top + 5 : bottom - 15)
            : "|ISHIDDEN=T";
        data += dataBlock(kind + "|OWNERPARTID=-1|COLOR=8388608|FONTID=1" + extra +
                          prop("TEXT", s) + prop("NAME", name) + token());
    };
    attribute("Manufacturer", part.brand);
    attribute("Manufacturer Part", part.name);
    attribute("Supplier 1", "LCSC");
    attribute("Supplier Part Number 1", part.id);
    attribute("Supplier Footprint", part.package);
    attribute("Datasheet", part.datasheet);
    attribute("ComponentLink1Description", "LCSC");
    attribute("ComponentLink1URL", "https://so.szlcsc.com/global.html?k=" + part.id);
    attribute("Footprint", pcbName.isEmpty() ? part.package : key);
    auto ref = clean(part.reference);
    ref.remove('?');
    attribute("Designator", (ref.isEmpty() ? "U" : ref) + "?", true);
    attribute("Comment", part.name, true);
    if (!pcbName.isEmpty()) {
        data += dataBlock("|RECORD=44");
        data += dataBlock("|RECORD=45|MODELTYPE=PCBLIB|DESCRIPTION=PCB footprint|MODELNAME=" + key +
                          "|DATAFILECOUNT=1|MODELDATAFILEKIND1=PCBLib" + prop("MODELDATAFILEENTITY1", pcbName) +
                          "|ISCURRENT=T" + token());
        data += dataBlock("|RECORD=46");
        QSet<QString> mapped;
        for (const auto &pin : part.pins) {
            const auto n = clean(pin.number);
            if (n.isEmpty() || mapped.contains(n)) continue;
            mapped.insert(n);
            data += dataBlock("|RECORD=47|DESINTF=" + n + "|DESIMPCOUNT=1|DESIMP0=" + n + "|ISTRIVIAL=T" + token());
        }
        data += dataBlock("|RECORD=48");
    }
    return data;
}


// Altium PCB coordinates are ten-thousandths of a mil.
qint32 pcb(double mm) {
    const auto value = mm * (10000000. / 25.4);
    if (!std::isfinite(value) || qAbs(value) > 2147483646.) fail("PCB 坐标超出 Altium 范围");
    return qRound(value);
}
QString mil(double mm) { return QString::number(pcb(mm) / 10000., 'f', 4) + "mil"; }
Bytes xy(const QPointF &p) { return le32(pcb(p.x())) + le32(pcb(p.y())); }
Bytes common(int layer) { return Bytes(1, char(layer)) + le16(12) + Bytes(10, char(0xff)); }

Bytes padRecord(const Pad &p) {
    if (p.shape == "custom" || !p.polygon.isEmpty()) fail("Altium 尚不支持自定义多边形焊盘");
    if (p.width <= 0 || p.height <= 0 || pcb(p.width) < 1 || pcb(p.height) < 1)
        fail("Altium 焊盘尺寸无效");
    if (p.shape != "rect" && p.shape != "roundrect" && p.shape != "circle" && p.shape != "oval")
        fail("无法识别的 Altium 焊盘形状");
    const int layer = p.layer == 12 || p.drillX > 0 || p.drillY > 0 ? 74 : p.layer == 2 ? 32 : 1;
    const double dx = p.drillX > 0 ? p.drillX : p.drillY, dy = p.drillY > 0 ? p.drillY : p.drillX;
    const int drill = pcb(qMin(dx, dy));
    const bool slot = drill && pcb(dx) != pcb(dy);
    const int width = pcb(p.width), height = pcb(p.height);
    const char shape = p.shape == "circle" || p.shape == "oval" ? 1 : p.shape == "roundrect" ? 9 : 2;
    const int roundness = qBound(0, qRound(200. * p.radius / qMin(p.width, p.height)), 100);
    Bytes main = common(layer) + xy(p.pos);
    main += (le32(width) + le32(height)).repeated(3);
    main += le32(drill) + Bytes(3, shape) + real64(p.angle) + char(p.plated);
    main.resize(114, '\0');
    auto put = [&main](int offset, int value) { qToLittleEndian<qint32>(value, main.data() + offset); };
    put(68, 100000); // thermal relief conductor width
    main[72] = 4;
    put(74, 100000);
    put(78, 200000);
    put(90, pcb(0.05));
    main[102] = 2;

    // Altium's extended pad stack holds the internal layers and the slot shape,
    // then local offsets, explicit shape codes and radius percentages for all layers.
    Bytes stack = le32(width).repeated(29) + le32(height).repeated(29) + Bytes(29, shape);
    stack += '\0';
    stack += char(slot ? 2 : 0);
    stack += le32(slot ? pcb(qMax(dx, dy)) : 0) + real64(slot && dy > dx ? 90. : 0.);
    stack += Bytes(256, '\0');
    stack += '\1';
    stack += Bytes(32, shape) + Bytes(32, char(roundness));
    return block(shortString(clean(p.number))) + block(shortString({})) + block(shortString("|&|0")) +
           block(shortString({})) + block(main) + block(stack);
}

int layerFor(int source) {
    // EasyEDA Pro lists solder mask before paste. AD orders those layers inversely.
    switch (source) {
    case 1: return 1;
    case 2: return 32;
    case 3: return 33;
    case 4: return 34;
    case 5: return 37;
    case 6: return 38;
    case 7: return 35;
    case 8: return 36;
    case 9: return 69;
    case 10: return 70;
    case 11: return 57;
    case 13: return 71;
    default: return 58;
    }
}

struct Footprint {
    Bytes data;
    Bytes indices;
    int count = 0;
    explicit Footprint(const QString &name) : data(block(shortString(name))) {}

    void add(char id, const QString &kind, const Bytes &payload) {
        if (count >= 100000 || data.size() > 64 * 1024 * 1024)
            fail("Altium 封装图元过多");
        data += id;
        data += payload;
        indices += dataBlock("|PRIMITIVEINDEX=" + QString::number(count++) + "|PRIMITIVEOBJECTID=" + kind);
    }

    void region(int layer, const QList<QPointF> &points, const QString &body = {}) {
        int n = int(points.size());
        if (n > 1 && points.first() == points.last()) --n;
        if (n < 3) return;
        Bytes shape = common(layer) + Bytes(5, '\0') + dataBlock(body) + le32(n);
        for (int i = 0; i < n; ++i) shape += real64(pcb(points[i].x())) + real64(pcb(points[i].y()));
        if (body.isEmpty()) add(11, "Region", block(shape));
        else add(12, "ComponentBody", block(shape));
    }

    void graphic(const Graphic &g) {
        auto pts = g.points;
        if (pts.isEmpty()) return;
        const int layer = layerFor(g.layer);
        const auto stroke = le32(pcb(qMax(0.001, g.width)));
        if (g.kind == "text") {
            if (g.text.isEmpty()) return;
            auto text = common(layer) + xy(pts.first()) + le32(pcb(g.height)) + le16(1) +
                        real64(g.angle) + char(layer == 34) + stroke;
            // Legacy stroke text uses a length-prefixed string, without a font table.
            add(5, "Text", block(text) + block(shortString(clean(g.text))));
            return;
        }
        if (pts.size() < 2) return;
        if (g.kind == "circle" || g.kind == "arc") {
            const auto c = circleFor(g);
            if (c.radius > 0 && !g.filled) {
                add(1, "Arc", block(common(layer) + xy(c.center) + le32(pcb(c.radius)) +
                                    real64(c.start) + real64(c.end) + stroke));
                return;
            }
            if (c.radius > 0) {
                const double sweep = c.end > c.start ? c.end - c.start : c.end - c.start + 360;
                pts.clear();
                for (int i = 0; i <= 64; ++i) {
                    const auto rad = qDegreesToRadians(c.start + sweep * i / 64.);
                    pts << c.center + c.radius * QPointF(std::cos(rad), std::sin(rad));
                }
            }
        } else if (g.kind == "rect") {
            const auto a = pts.first(), b = pts.last();
            pts = {a, {b.x(), a.y()}, b, {a.x(), b.y()}, a};
        }
        if (g.filled && pts.size() >= 3) {
            region(layer, pts);
            return;
        }
        if (g.kind == "polygon" && pts.first() != pts.last()) pts.append(pts.first());
        for (qsizetype i = 1; i < pts.size(); ++i) {
            if (pts[i - 1] != pts[i])
                add(4, "Track", block(common(layer) + xy(pts[i - 1]) + xy(pts[i]) + stroke + Bytes(3, '\0')));
        }
    }
};

struct Model {
    Bytes metadata;
    Bytes payload;
};
using Models = QMap<QString, Model>;

void embed(const Part &part, Footprint &fp, Models &models) {
    if (part.step.isEmpty()) return;
    const auto id = QUuid::createUuid().toString().toUpper();
    const auto name = clean(part.modelName.isEmpty() ? componentName(part) + ".step" : part.modelName);
    auto degrees = [](double value) { return QString::number(value, 'f', 6); };
    const QString angles = "|ROTX=" + degrees(part.rx) + "|ROTY=" + degrees(part.ry) + "|ROTZ=" + degrees(part.rz);
    const auto meta = dataBlock("EMBED=TRUE|MODELSOURCE=Undefined|ID=" + id + angles +
                                "|DZ=" + QString::number(pcb(part.z)) + "|CHECKSUM=0|NAME=" + name);
    // Omit the 4-byte Qt length prefix, leaving the actual zlib stream.
    auto compressed = qCompress(part.step, 3);
    if (compressed.size() <= 4) fail("无法压缩 STEP 模型");
    models.insert(id, {meta, compressed.mid(4)});
    const auto body = "|V7_LAYER=MECHANICAL1|NAME=WaveTrace|KIND=0|SUBPOLYINDEX=-1|UNIONINDEX=0"
                      "|ISSHAPEBASED=FALSE|ARCRESOLUTION=0.5mil|BODYOPACITY3D=1.0|BODYCOLOR3D=8421504"
                      "|STANDOFFHEIGHT=0mil|MODELID=" + id +
                      "|MODEL.CHECKSUM=0|MODEL.EMBED=TRUE|MODEL.NAME=" + name +
                      "|MODEL.2D.X=" + mil(part.x) + "|MODEL.2D.Y=" + mil(part.y) +
                      "|MODEL.2D.ROTATION=0|MODEL.3D.ROTX=" + degrees(part.rx) + "|MODEL.3D.ROTY=" + degrees(part.ry) +
                      "|MODEL.3D.ROTZ=" + degrees(part.rz) + "|MODEL.3D.DZ=" + mil(part.z) +
                      "|MODEL.MODELTYPE=1|MODEL.MODELSOURCE=Undefined";
    // Outline for viewers without 3D rendering. Geometry remains in the STEP.
    double x = .1, y = .1;
    for (const auto &p : part.pads) {
        x = qMax(x, qAbs(p.pos.x()) + p.width / 2);
        y = qMax(y, qAbs(p.pos.y()) + p.height / 2);
    }
    fp.region(57, {{-x,-y}, {x,-y}, {x,y}, {-x,y}}, body);
}

Streams footprint(const Part &part, const QString &name, Models &models, bool model) {
    Footprint fp(name);
    for (const auto &pad : part.pads) fp.add(2, "Pad", padRecord(pad));
    for (const auto &g : part.footprintGraphics) {
        // The native pad already generates paste. A separate stencil would
        // double-print unless its pad apertures were suppressed first.
        if (g.layer != 7 && g.layer != 8) fp.graphic(g);
    }
    if (model) embed(part, fp, models);
    const auto params = prop("PATTERN", name) + prop("DESCRIPTION", part.package) +
                        prop("LCSC", part.id) + prop("MANUFACTURER", part.brand);
    return {{"Header", le32(fp.count)}, {"Parameters", dataBlock(params)}, {"Data", fp.data},
            {"WideStrings", dataBlock({})}, {"UniqueIdPrimitiveInformation/Header", le32(fp.count)},
            {"UniqueIdPrimitiveInformation/Data", fp.indices}};
}


struct Entry {
    QString name, id, description, brand, package;
    int parts = 0, primitives = 0, weight = 0;
    Streams streams;
};

Entry describe(const QString &name, const Streams &streams, bool board) {
    Entry e;
    e.name = name;
    e.streams = streams;
    const auto data = streams.value("Data");
    qsizetype pos = 0;
    if (board) {
        const auto header = streams.value("Header");
        const auto n = number(header);
        if (n > 1000000 || data.isEmpty()) fail("Altium 封装数据无效");
        e.primitives = int(n);
        const auto parameters = fields(next(streams.value("Parameters"), pos));
        e.name = parameters.value("PATTERN", name);
        e.id = parameters.value("LCSC");
        e.brand = parameters.value("MANUFACTURER");
        e.description = parameters.value("DESCRIPTION");
        e.package = e.description;
    } else {
        while (pos < data.size()) {
            int flags = 0;
            const auto record = next(data, pos, &flags);
            if (++e.weight > 100000) fail("Altium 符号记录过多");
            if (flags) continue;
            const auto values = fields(record);
            if (values.value("RECORD") == "1") {
                e.name = values.value("LIBREFERENCE", name);
                e.description = values.value("COMPONENTDESCRIPTION");
                e.parts = values.value("PARTCOUNT").toInt();
            } else if (values.value("RECORD") == "41") {
                const auto key = values.value("NAME").toUpper();
                const auto text = values.value("TEXT");
                if (key == "SUPPLIER PART NUMBER 1" || key == "SUPPLIER PART" || key == "LCSC") e.id = text;
                if ((key == "FOOTPRINT" && e.package.isEmpty()) || key == "SUPPLIER FOOTPRINT") e.package = text;
                if (key == "MANUFACTURER") e.brand = text;
            }
        }
        if (e.parts < 1) fail("Altium 符号缺少有效分部信息");
    }
    static const QRegularExpression lcsc("^C[1-9][0-9]{0,9}$");
    e.id = e.id.trimmed().toUpper();
    if (!lcsc.match(e.id).hasMatch()) e.id = e.name.section('_', -1).toUpper();
    if (!lcsc.match(e.id).hasMatch()) e.id.clear();
    return e;
}

QString pcbSettings(const QString &path) {
    const auto now = QDateTime::currentDateTime();
    QString props = "FILENAME=" + clean(QDir::toNativeSeparators(path)) +
                    "|KIND=Protel_Advanced_PCB_Library|VERSION=3.00|DATE=" + now.toString("MM/dd/yyyy") +
                    "|TIME=" + now.toString("HH:mm:ss") + "|LAYERSTACKSTYLE=0";
    static const QMap<int, QString> names {
        {1,"Top Layer"}, {32,"Bottom Layer"}, {33,"Top Overlay"}, {34,"Bottom Overlay"},
        {35,"Top Paste"}, {36,"Bottom Paste"}, {37,"Top Solder"}, {38,"Bottom Solder"},
        {55,"Drill Guide"}, {56,"Keep-Out Layer"}, {73,"Drill Drawing"}, {74,"Multi-Layer"}
    };
    for (int i = 1; i <= 74; ++i) {
        QString label = names.value(i);
        const bool mechanical = i >= 57 && i <= 72;
        if (mechanical) label = "Mechanical " + QString::number(i - 56);
        if (i >= 2 && i <= 31) label = "Mid-Layer " + QString::number(i - 1);
        if (i >= 39 && i <= 54) label = "Internal Plane " + QString::number(i - 38);
        const auto key = "|LAYER" + QString::number(i);
        props += key + "NAME=" + label + key + "NEXT=" + (i == 1 ? "32" : "0") +
                 key + "PREV=" + (i == 32 ? "1" : "0") + key + "MECHENABLED=" +
                 (mechanical ? "TRUE" : "FALSE");
    }
    return props;
}

// Preserve the original streams when joining libraries, including pad stacks,
// embedded models and vendor-specific per-component records.
struct Library {
    bool board;
    QList<Entry> entries;
    QMap<QString, qsizetype> names;
    Models models;
    Streams auxiliary;
    explicit Library(bool pcb) : board(pcb) {}

    void add(const Entry &e) {
        const auto key = e.name.toCaseFolded();
        if (names.contains(key)) {
            if (entries[names.value(key)].streams != e.streams)
                fail("同名元件数据不一致，已停止合并 (" + e.name.left(80) + ")");
            return;
        }
        if (entries.size() >= 10000) fail("Altium 元件数量超出限制");
        names.insert(key, entries.size());
        entries.append(e);
    }
    void addModel(const QString &id, const Model &m) {
        auto it = models.constFind(id);
        if (it != models.cend() && (it->metadata != m.metadata || it->payload != m.payload))
            fail("Altium 模型标识冲突，请检查源库");
        models.insert(id, m);
    }
    void read(const QString &path, bool merge) {
        auto files = readFile(path);
        const auto header = files.take("FileHeader");
        if (board ? !header.contains("PCB") : !header.contains("Schematic Library"))
            fail("文件格式和扩展名不匹配");
        qsizetype pos = 0;
        const auto index = board ? files.take("Library/Data") : header;
        const auto properties = next(index, pos);
        const auto expected = pos + 4 <= index.size() ? number(index, pos) :
                              fields(properties).value("COMPCOUNT").toUInt();
        if (board) {
            files.remove("Library/Header");
            const auto table = files.take("Library/Models/Data");
            const auto countBytes = files.take("Library/Models/Header");
            const auto count = countBytes.isEmpty() ? 0 : number(countBytes);
            if (count > 10000) fail("3D 模型数量无效");
            pos = 0;
            for (quint32 i = 0; i < count; ++i) {
                const auto meta = next(table, pos);
                const auto id = fields(meta).value("ID").toUpper();
                const auto bytes = files.take("Library/Models/" + QString::number(i));
                if (id.isEmpty() || (merge && bytes.isEmpty())) fail("Altium 内嵌模型数据不完整");
                addModel(id, {block(meta), bytes});
            }
            if (merge && pos != table.size()) fail("Altium 模型索引长度无效");
        }
        QMap<QString, Streams> groups;
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            const auto split = it.key().indexOf('/');
            if (split < 0 || (board && it.key().startsWith("Library/"))) {
                if (!merge) continue;
                if (it.key() == "SectionKeys" || it.key() == "SectionKeys/Data")
                    fail("合并暂不支持带独立名称映射的 Altium 库");
                if (auxiliary.contains(it.key()) && auxiliary.value(it.key()) != it.value())
                    fail("源库共享资源不一致，不能安全合并 (" + it.key() + ")");
                auxiliary.insert(it.key(), it.value());
            } else {
                groups[it.key().first(split)][it.key().mid(split + 1)] = it.value();
            }
        }
        int found = 0;
        for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
            if (!it->contains("Data")) {
                if (merge) fail("无法安全合并 Altium 附加目录 " + it.key());
                continue;
            }
            const auto item = describe(it.key(), *it, board);
            if (merge && item.name != it.key()) fail("源库内部名称映射需要手动处理 " + it.key());
            add(item);
            ++found;
        }
        if (found == 0 || (merge && expected != quint32(found)))
            fail("Altium 元件目录与文件索引不一致");
    }

    Streams serialize(const QString &path) const {
        Streams files = auxiliary;
        Bytes index = le32(int(entries.size()));
        int weight = 0;
        for (const auto &e : entries) {
            index += block(shortString(e.name));
            weight += e.weight;
            for (auto it = e.streams.cbegin(); it != e.streams.cend(); ++it)
                files.insert(e.name + "/" + it.key(), it.value());
        }
        if (board) {
            const auto label = QStringLiteral("PCB 6.0 Binary Library File");
            files["FileHeader"] = le32(int(label.size())) + shortString(label);
            files["Library/Header"] = le32(1);
            files["Library/Data"] = dataBlock(pcbSettings(path)) + index;
            for (const QString section : {"Library/Textures/", "Library/ModelsNoEmbed/"}) {
                if (!files.contains(section + "Header")) files[section + "Header"] = le32(0);
                if (!files.contains(section + "Data")) files[section + "Data"] = {};
            }
            files["Library/Models/Header"] = le32(int(models.size()));
            Bytes meta;
            int i = 0;
            for (const auto &model : models) {
                files["Library/Models/" + QString::number(i++)] = model.payload;
                meta += model.metadata;
            }
            files["Library/Models/Data"] = meta;
        } else {
            QString info = "|HEADER=Protel for Windows - Schematic Library Editor Binary File Version 5.0|WEIGHT=" +
                           QString::number(weight) +
                           "|MINORVERSION=2|FONTIDCOUNT=1|SIZE1=10|FONTNAME1=Times New Roman"
                           "|SYSTEMFONT=1|USEMBCS=T|ISBOC=T|SNAPGRIDON=T|SNAPGRIDSIZE=10"
                           "|VISIBLEGRIDON=T|VISIBLEGRIDSIZE=10|DISPLAY_UNIT=0|COMPCOUNT=" +
                           QString::number(entries.size());
            for (qsizetype i = 0; i < entries.size(); ++i) {
                const auto &e = entries[i];
                const auto n = QString::number(i);
                info += prop("LIBREF" + n, e.name) + prop("COMPDESCR" + n, e.description) +
                        "|PARTCOUNT" + n + "=" + QString::number(e.parts);
            }
            files["FileHeader"] = dataBlock(info) + index;
            if (!files.contains("Storage")) files["Storage"] = dataBlock("|HEADER=Icon storage");
        }
        return files;
    }
};

struct Pair {
    Library sch{false}, pcb{true};

    void add(const Job &job, const Part &part, const QString &base) {
        const auto name = componentName(part);
        if (sch.names.contains(name.toCaseFolded()) || pcb.names.contains(name.toCaseFolded()))
            fail("元件库中已有此名称 " + name);
        Entry symbol, pattern;
        Models models;
        if (job.symbol) {
            if (part.pins.isEmpty() && part.symbolGraphics.isEmpty()) fail("缺少原理图数据");
            const auto data = schematic(part, name, job.footprint ? base + ".PcbLib" : QString());
            symbol = describe(name, {{"Data", data}}, false);
        }
        if (job.footprint) {
            if (part.pads.isEmpty()) fail("缺少焊盘数据");
            pattern = describe(name, footprint(part, name, models, job.model), true);
        }
        if (job.symbol) sch.add(symbol);
        if (job.footprint) pcb.add(pattern);
        pcb.models.insert(models);
    }

    // A SchLib can explicitly reference the original .PcbLib. Only rebind
    // models actually present in the new paired library. Other vendor links
    // and all opaque binary data are retained byte for byte.
    void relink(const QString &newLibrary) {
        if (pcb.entries.isEmpty()) return;
        for (auto &part : sch.entries) {
            auto &data = part.streams["Data"];
            Bytes updated;
            qsizetype pos = 0;
            while (pos < data.size()) {
                int flags = 0;
                const auto original = next(data, pos, &flags);
                if (flags || !original.startsWith("|RECORD=45|")) {
                    updated += block(original, flags);
                    continue;
                }
                const auto values = fields(original);
                if (values.value("MODELTYPE").toUpper() != "PCBLIB" ||
                    !pcb.names.contains(values.value("MODELNAME").toCaseFolded()) ||
                    !values.contains("MODELDATAFILEENTITY1")) {
                    updated += block(original, flags);
                    continue;
                }
                auto tokens = original.chopped(original.endsWith('\0') ? 1 : 0).split('|');
                for (auto it = tokens.begin(); it != tokens.end();) {
                    const auto key = it->left(it->indexOf('=')).toUpper();
                    if (key == "MODELDATAFILEENTITY1" || key == "%UTF8%MODELDATAFILEENTITY1")
                        it = tokens.erase(it);
                    else ++it;
                }
                updated += block(tokens.join('|') + prop("MODELDATAFILEENTITY1", newLibrary).toUtf8() + '\0');
            }
            data = std::move(updated);
        }
    }
    void publish(const Job &job, const QString &base) const {
        static const QRegularExpression bad("[\\x00-\\x1f<>:\"/\\\\|?*]");
        if (base.isEmpty() || base.startsWith('.') || base.endsWith('.') || bad.match(base).hasMatch())
            fail("库文件名称无效");
        const QDir out(job.output);
        if (!out.isAbsolute() || !out.exists()) fail("输出目录无效");
        QTemporaryDir tmp(out.filePath(".altium-XXXXXX"));
        if (!tmp.isValid()) fail("无法建立临时导出目录");
        QStringList files;
        for (const auto *lib : {&sch, &pcb}) {
            if (lib->entries.isEmpty()) continue;
            const auto file = base + (lib->board ? ".PcbLib" : ".SchLib");
            const auto dest = out.filePath(file);
            if (QFileInfo::exists(dest)) fail("不会覆盖现有库文件 " + file);
            saveFile(tmp.filePath(file), lib->serialize(dest));
            files << file;
        }
        // Only expose fully written and verified streams to the caller. The
        // destination is new and non-overwriting rename protects existing files.
        for (const auto &file : files)
            if (!QFile::rename(tmp.filePath(file), out.filePath(file))) fail("无法发布文件 " + file);
    }
};
} // namespace


QJsonObject writeAltium(const Job &job, const QList<Part> &parts) {
    if (!job.symbol && !job.footprint) return failure("Altium 至少需要符号或封装");
    Pair combined;
    int count = 0;
    QStringList warnings, failed;
    for (const auto &part : parts) {
        try {
            if (job.merge) {
                combined.add(job, part, job.library);
            } else {
                const auto key = componentName(part);
                Pair individual;
                individual.add(job, part, key);
                individual.publish(job, key);
            }
            if (job.symbol) {
                auto offGrid = [](double mm) { return qAbs(std::remainder(mm, 0.254)) > 0.00001; };
                for (const auto &pin : part.pins) {
                    if (offGrid(pin.pos.x()) || offGrid(pin.pos.y()) || offGrid(pin.length)) {
                        warnings << part.id + " · 原理图引脚已对齐 10 mil 网格，请核对连接点";
                        break;
                    }
                }
            }
            if (job.footprint && job.model && part.step.isEmpty())
                warnings << part.id + " · 未取得 STEP 模型";
            ++count;
        } catch (const QString &problem) {
            failed << part.id;
            warnings << part.id + " · " + problem;
        }
    }
    if (job.merge && count) {
        try { combined.publish(job, job.library); }
        catch (const QString &msg) { return failure(msg); }
    }
    return {{"ok", count > 0}, {"message", count ? "Altium 导出完成" : "没有可导出的 Altium 元件"},
            {"success", count}, {"warnings", QJsonArray::fromStringList(warnings.mid(0, 25))},
            {"failed", QJsonArray::fromStringList(failed)}};
}

namespace {
// Compare generated content without mistaking random per-export identifiers
// for changes in the component. Embedded model bytes must match as well.
Bytes withoutTokens(Bytes data) {
    qsizetype pos = 0;
    while (pos < data.size()) {
        int flags = 0;
        const Bytes record = next(data, pos, &flags);
        if (flags) continue;
        const auto id = record.indexOf("|UNIQUEID=");
        if (id < 0) continue;
        const auto first = id + 10;
        const auto end = first + 8;
        if (end < record.size() && (record.at(end) == '|' || record.at(end) == 0))
            data.replace(pos - record.size() + first, 8, "00000000");
    }
    return data;
}

Bytes embeddedId(const Bytes &data) {
    const auto pos = data.indexOf("|MODELID={");
    if (pos < 0 || data.size() < pos + 47) return {};
    const auto id = data.mid(pos + 9, 38);
    return !QUuid(QString::fromLatin1(id)).isNull() ? id : Bytes{};
}

bool sameEntry(const Entry &a, const Entry &b, const Library &old, const Library &added) {
    auto left = a.streams, right = b.streams;
    if (left.take("Data").isEmpty() || right.take("Data").isEmpty() || left != right) return false;
    const auto first = a.streams.value("Data"), second = b.streams.value("Data");
    if (!old.board) return withoutTokens(first) == withoutTokens(second);
    const auto x = embeddedId(first), y = embeddedId(second);
    if (x.isEmpty() || y.isEmpty()) return first == second;
    const auto i = old.models.constFind(QString::fromLatin1(x));
    const auto j = added.models.constFind(QString::fromLatin1(y));
    if (i == old.models.cend() || j == added.models.cend()) return false;
    return i->payload == j->payload && i->metadata == Bytes(j->metadata).replace(y, x) &&
           first == Bytes(second).replace(y, x);
}

// Append to the existing indexes in place in memory. Do not reconstruct the
// vendor's settings, font table, object identifiers or original stream order.
void extendIndex(Bytes &table, bool board, int prior, const QList<Entry> &extra) {
    qsizetype pos = 0;
    auto params = next(table, pos);
    const bool withIndex = pos < table.size();
    if ((board && !withIndex) || (withIndex && number(table, pos) != quint32(prior)))
        fail("原库元件索引与目录不一致");
    Bytes index;
    const int count = prior + int(extra.size());
    if (withIndex) index = le32(count) + table.mid(pos + 4);
    Bytes properties;
    qint64 weight = 0;
    int i = prior;
    for (const auto &item : extra) {
        if (withIndex) index += block(shortString(item.name));
        if (board) continue;
        const auto suffix = QString::number(i++);
        properties += (prop("LIBREF" + suffix, item.name) + prop("COMPDESCR" + suffix, item.description) +
                       "|PARTCOUNT" + suffix + "=" + QString::number(item.parts)).toUtf8();
        weight += item.weight;
    }
    if (!board) {
        if (!params.endsWith('\0')) fail("原始符号库头部格式无法安全追加");
        params.chop(1);
        auto tokens = params.split('|');
        bool updated = false;
        for (auto &field : tokens) {
            const auto name = field.first(qMax<qsizetype>(0, field.indexOf('='))).toUpper();
            if (name == "COMPCOUNT") {
                field = "COMPCOUNT=" + Bytes::number(count);
                updated = true;
            } else if (name == "WEIGHT") {
                field = "WEIGHT=" + Bytes::number(weight + field.mid(7).toUInt());
            }
        }
        if (!updated) fail("原始符号库缺少元件数量信息");
        params = tokens.join('|') + properties + '\0';
    }
    table = block(params) + index;
}
} // namespace

// A PcbLib keeps its STEP count in a four-byte stream. Do not read all
// drawings or decompress models just to populate the directory picker.
bool Append::embeddedModels(const QString &path) {
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    constexpr DWORD mode = STGM_READ | STGM_SHARE_EXCLUSIVE;
    Com<IStorage> root, library, models;
    check(StgOpenStorage(native.c_str(), nullptr, STGM_READ | STGM_SHARE_DENY_WRITE, nullptr, 0, &root.p));
    check(root->OpenStorage(L"Library", nullptr, mode, nullptr, 0, &library.p));
    const auto status = library->OpenStorage(L"Models", nullptr, mode, nullptr, 0, &models.p);
    if (status == STG_E_FILENOTFOUND) return false;
    check(status);
    Com<IStream> header;
    const auto stream = models->OpenStream(L"Header", nullptr, mode, 0, &header.p);
    if (stream == STG_E_FILENOTFOUND) return false;
    check(stream);
    quint32 count = 0;
    ULONG read = 0;
    check(header->Read(&count, sizeof(count), &read));
    if (read != sizeof(count) || qFromLittleEndian(count) > 10000) fail("Altium 模型索引无效");
    return count > 0;
}

bool Append::altium(const QString &existing, const QString &incoming, const QString &result) {
    const bool board = existing.endsWith(".PcbLib", Qt::CaseInsensitive);
    Library old(board), added(board);
    old.read(existing, true);
    added.read(incoming, true);
    QList<Entry> extra;
    for (const auto &part : std::as_const(added.entries)) {
        const auto current = old.names.value(part.name.toCaseFolded(), -1);
        if (current < 0) extra.append(part);
        else if (!sameEntry(old.entries.at(current), part, old, added))
            fail("同名元件内容冲突 " + part.name.left(80));
    }
    if (extra.isEmpty()) return false;
    if (old.entries.size() + extra.size() > 10000) fail("追加后元件数超过 10000");
    auto files = readFile(existing);
    int modelCount = old.models.size();
    for (const auto &part : std::as_const(extra)) {
        for (auto it = part.streams.cbegin(); it != part.streams.cend(); ++it) {
            const auto name = part.name + "/" + it.key();
            if (files.contains(name)) fail("Altium 流重名 " + name.left(80));
            files.insert(name, it.value());
        }
        if (!board) continue;
        const auto id = QString::fromLatin1(embeddedId(part.streams.value("Data")));
        if (id.isEmpty()) continue;
        const auto model = added.models.constFind(id);
        if (model == added.models.cend() || old.models.contains(id)) fail("追加的模型标识无效或重复");
        const auto slot = "Library/Models/" + QString::number(modelCount++);
        if (files.contains(slot)) fail("原库的模型索引已占用");
        files[slot] = model->payload;
        files["Library/Models/Data"] += model->metadata;
        files["Library/Models/Header"] = le32(modelCount);
    }
    extendIndex(files[board ? "Library/Data" : "FileHeader"], board, old.entries.size(), extra);
    saveFile(result, files);
    Library check(board);
    check.read(result, true);
    if (check.entries.size() != old.entries.size() + extra.size() || check.models.size() != modelCount)
        fail("追加后的 Altium 库回读失败");
    return true;
}

QJsonObject inspectAltium(const QString &path) {
    const auto info = QFileInfo(path);
    const auto ext = info.suffix().toLower();
    if (ext != "pcblib" && ext != "schlib") return failure("请选择 Altium 元件库");
    try {
        Library lib(ext == "pcblib");
        lib.read(path, false);
        QJsonArray items;
        qint64 size = 0;
        for (const auto &e : lib.entries) {
            QJsonObject row{{"id", e.id}, {"name", e.name.left(160)}, {"brand", e.brand.left(120)},
                            {"package", e.package.left(160)}, {"description", e.description.left(240)},
                            {"filename", info.fileName()}, {"index", int(items.size() + 1)}};
            if (lib.board) row["primitives"] = e.primitives;
            else row["parts"] = e.parts;
            size += QJsonDocument(row).toJson(QJsonDocument::Compact).size() + 1;
            if (size > 3 * 1024 * 1024 || items.size() >= 1000) break;
            items.append(row);
        }
        const auto n = int(lib.entries.size());
        return {{"ok", true}, {"message", QString("共 %1 项").arg(n)}, {"items", items}, {"success", n},
                {"total", n}, {"models", int(lib.models.size())}};
    } catch (const QString &msg) { return failure(msg); }
}

QJsonObject mergeAltium(const Job &job, const QString &inputDir) {
    try {
        QDir dir(inputDir);
        if (!dir.isAbsolute() || !dir.exists()) fail("Altium 输入目录无效");
        const auto files = dir.entryInfoList({"*.SchLib", "*.PcbLib"}, QDir::Files | QDir::NoSymLinks, QDir::Name);
        if (files.isEmpty()) return failure("没有找到 Altium 源库");
        if (files.size() > 2000) return failure("单次可合并最多 2000 个 Altium 源文件");
        Pair pair;
        qint64 size = 0;
        for (const auto &f : files) {
            size += f.size();
            if (size > maxLibrarySize) fail("单次合并的 Altium 文件总量不能超过 256 MiB");
            auto &lib = f.suffix().toLower() == "pcblib" ? pair.pcb : pair.sch;
            lib.read(f.absoluteFilePath(), true);
        }
        pair.relink(job.library + ".PcbLib");
        pair.publish(job, job.library);
        const auto summary = QString("合并了 %1 个符号和 %2 个封装，原库已保留")
            .arg(pair.sch.entries.size()).arg(pair.pcb.entries.size());
        return {{"ok", true}, {"success", int(files.size())}, {"message", summary}, {"detail", summary}};
    } catch (const QString &msg) { return failure(msg); }
}
} // namespace EdaCpp
#endif
