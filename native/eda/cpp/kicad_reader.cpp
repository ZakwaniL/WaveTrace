#include "kicad_io.h"
#include "append.h"
#include <QDirIterator>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <algorithm>
#include <utility>

namespace EdaCpp {
namespace {
using namespace KiCad;
constexpr qint64 maxBytes = 256LL * 1024 * 1024;
constexpr int maxItems = 100000;

struct Span {
    qsizetype begin = 0, end = 0;
    bool empty() const { return end <= begin; }
    QByteArrayView view(const QByteArray &data) const { return QByteArrayView(data).sliced(begin, end - begin); }

    QString value(const QByteArray &data) const {
        const auto bytes = view(data);
        if (!bytes.startsWith('"'))
            return QString::fromUtf8(bytes);
        QByteArray out;
        for (qsizetype i = 1; i < bytes.size() - 1; ++i) {
            if (bytes[i] == '\\' && i + 2 < bytes.size()) {
                const auto ch = bytes[++i];
                switch (ch) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case '"': case '\\': out += ch; break;
                default: out += '\\'; out += ch; break;
                }
            } else {
                out += bytes[i];
            }
        }
        return QString::fromUtf8(out);
    }
};

struct Item {
    Span block, footprint;
    QList<Span> models;
    QString name, id, manufacturer, description, package, parent;
    int units = 1, primitives = 0;
};

// A bounded S-expression scanner. Keep byte ranges so a merge preserves arbitrary
// drawing primitives, future KiCad attributes, property alignment and precision.
class Document {
public:
    QByteArray data;
    QList<Item> items;
    bool board = false;
    int version = 0;
    qsizetype closingParen = 0;

    bool read(const QString &path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly) || f.size() <= 0 || f.size() > maxBytes)
            return false;
        data = f.read(std::min(f.size(), maxBytes));
        if (data.size() != f.size() || f.error() != QFile::NoError || data.contains('\0') || !data.isValidUtf8())
            return false;
        if (data.startsWith("\xef\xbb\xbf"))
            cursor = 3;
        board = path.endsWith(".kicad_mod", Qt::CaseInsensitive);
        skip();
        if (!form(0))
            return false;
        skip();
        return cursor == data.size() && (board || version > 0);
    }

private:
    qsizetype cursor = 0;
    char current() const { return cursor < data.size() ? data.at(cursor) : '\0'; }
    bool blank() const { return static_cast<unsigned char>(current()) <= ' '; }
    void skip() {
        while (cursor < data.size()) {
            if (current() == ';' || current() == '#') {
                auto end = data.indexOf('\n', cursor);
                cursor = end < 0 ? data.size() : end + 1;
            } else if (blank()) {
                ++cursor;
            } else {
                break;
            }
        }
    }

    bool atom(Span &out) {
        out.begin = cursor;
        if (current() == '"') {
            ++cursor;
            while (cursor < data.size() && current() != '"') {
                if (current() == '\\')
                    ++cursor;
                ++cursor;
            }
            if (current() != '"')
                return false;
            ++cursor;
        } else {
            while (!blank() && current() != '(' && current() != ')' && current() != '"')
                ++cursor;
        }
        out.end = cursor;
        skip();
        return !out.empty();
    }

    bool form(int depth) {
        if (depth > 64 || current() != '(')
            return false;
        const auto start = cursor++;
        skip();
        Span tag, first, second;
        if (!atom(tag))
            return false;
        const auto head = tag.view(data);
        if (depth == 0 && (board ? head != "footprint" && head != "module" : head != "kicad_symbol_lib"))
            return false;
        for (Span *target : {&first, &second}) {
            if (current() == '(' || current() == ')')
                break;
            if (!atom(*target))
                return false;
        }

        const bool top = board ? depth == 0 : depth == 1 && head == "symbol";
        if (top) {
            if (items.size() >= maxItems || first.empty() || first.end - first.begin > 4096)
                return false;
            Item item;
            item.name = first.value(data);
            if (item.name.isEmpty())
                return false;
            item.block.begin = start;
            items.append(item);
        }
        if (depth == 1 && head == "version") {
            version = first.view(data).toInt();
            if (version < 10000000 || version > 99999999)
                return false;
        }
        if (!items.isEmpty() && items.back().block.end == 0 && !top) {
            auto &item = items.back();
            if (board && depth == 1) {
                if (head == "model" && !first.empty()) {
                    if (item.models.size() >= 1024)
                        return false;
                    item.models.append(first);
                } else if (head == "descr") {
                    item.description = first.value(data).left(240);
                } else if (head == "pad" || head.startsWith("fp_")) {
                    ++item.primitives;
                }
            } else if (!board) {
                if (depth == 2 && head == "extends") {
                    if (first.empty() || first.end - first.begin > 4096)
                        return false;
                    item.parent = first.value(data);
                } else if (depth == 2 && head == "property" && !second.empty()) {
                    const auto key = first.value(data).toLower();
                    if (key == "footprint") {
                        item.footprint = second;
                        item.package = second.value(data).left(160);
                    } else if (key == "manufacturer") {
                        item.manufacturer = second.value(data).left(120);
                    } else if (key == "description" || key == "ki_description") {
                        item.description = second.value(data).left(240);
                    } else if (key.startsWith("lcsc") || key == "supplier part") {
                        item.id = second.value(data).trimmed().toUpper().left(32);
                    }
                } else if (depth == 2 && head == "symbol") {
                    const int number = first.value(data).section('_', -2, -2).toInt();
                    item.units = std::max(item.units, number);
                } else if (depth == 3 && (head == "pin" || head == "rectangle" || head == "polyline" ||
                           head == "circle" || head == "arc" || head == "bezier" || head == "text")) {
                    ++item.primitives;
                }
            }
        }
        while (current() != ')') {
            if (current() == '(') {
                if (!form(depth + 1))
                    return false;
                skip();
            } else {
                Span unused;
                if (!atom(unused))
                    return false;
            }
        }
        if (depth == 0)
            closingParen = cursor;
        ++cursor;
        if (top)
            items.back().block.end = cursor;
        return true;
    }
};

QJsonObject row(const Item &item, const QString &filename, int index) {
    static const QRegularExpression number(R"(\AC[1-9][0-9]{0,9}\z)");
    auto id = item.id;
    if (!number.match(id).hasMatch())
        id = item.name.section('_', -1).toUpper();
    if (!number.match(id).hasMatch())
        id.clear();
    return {{"id", id}, {"name", item.name.left(160)}, {"package", item.package},
            {"brand", item.manufacturer}, {"description", item.description}, {"parts", item.units},
            {"index", index}, {"filename", filename}, {"primitives", item.primitives}};
}
} // namespace

// A normal merge creates a new library. An append instead preserves every
// byte of the original, including comments, extensions and symbol ordering.
bool Append::symbols(const QString &existing, const QString &incoming, const QString &result) {
    Document old, added;
    if (!old.read(existing) || !added.read(incoming) || added.items.isEmpty())
        throw QString("KiCad 符号库不可读或格式无效");
    if (old.version != added.version)
        throw QString("KiCad 符号库版本不同，无法安全追加，请先导出为新库");
    QHash<QString, QByteArrayView> names;
    for (const auto &item : std::as_const(old.items)) {
        if (names.contains(item.name)) throw QString("原库中存在重名符号 " + item.name.left(80));
        names.insert(item.name, item.block.view(old.data));
    }
    QByteArray extra;
    for (const auto &item : std::as_const(added.items)) {
        const auto block = item.block.view(added.data);
        if (names.contains(item.name)) {
            if (names.value(item.name) != block)
                throw QString("同名符号内容冲突 " + item.name.left(80));
            continue;
        }
        names.insert(item.name, block);
        extra += "\n  ";
        extra.append(block);
    }
    if (extra.isEmpty()) return false;
    if (names.size() > maxItems || old.data.size() + extra.size() + 1 > maxBytes)
        throw QString("追加后符号库超出容量限制");
    old.data.insert(old.closingParen, extra + '\n');
    if (!KiCad::save(result, old.data)) throw QString("无法生成追加后的 KiCad 符号库");
    Document check;
    if (!check.read(result) || check.items.size() != names.size() || check.data != old.data)
        throw QString("追加后的 KiCad 符号库回读失败");
    return true;
}

QJsonObject inspectKiCad(const QString &path) {
    Document doc;
    if (!doc.read(path))
        return KiCad::failure("KiCad 文件不可读、格式无效或超过 256 MiB");
    const QString filename = QFileInfo(path).fileName();
    QJsonArray entries;
    int bytes = 0, models = 0;
    for (const auto &item : std::as_const(doc.items)) {
        models += item.models.size();
        if (entries.size() >= 1000 || bytes > 3 * 1024 * 1024)
            continue;
        auto obj = row(item, filename, entries.size() + 1);
        bytes += QJsonDocument(obj).toJson(QJsonDocument::Compact).size();
        if (bytes <= 3 * 1024 * 1024)
            entries.append(obj);
    }
    const int n = doc.items.size();
    auto result = KiCad::report(n, QString("KiCad 共 %1 项").arg(n), {});
    result["ok"] = true;
    result["total"] = n;
    result["items"] = entries;
    result["models"] = models;
    return result;
}

namespace {

struct Folder {
    QStringList libraries;
    QHash<QString, QString> models;

    // Include immediate .pretty and .3dshapes directories only, not backups.
    // Never follow external paths or environment variables from footprint files.
    bool collect(const QString &root, const QString &output) {
        const QFileInfo base(root);
        if (!base.isDir() || base.isSymLink() || base.isJunction() || !base.isReadable())
            return false;
        const auto excluded = QFileInfo(output).canonicalFilePath();
        const auto rootPath = base.canonicalFilePath();
        if (rootPath.isEmpty() || excluded.compare(rootPath, Qt::CaseInsensitive) == 0)
            return false;
        QStringList pending{rootPath};
        qint64 bytes = 0;
        int visited = 0;
        while (!pending.isEmpty()) {
            const auto current = pending.takeLast();
            const bool top = current == rootPath;
            QDirIterator it(current, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks);
            while (it.hasNext()) {
                if (++visited > 30000)
                    return false;
                const auto info = it.nextFileInfo();
                if (info.isSymLink() || info.isJunction())
                    continue;
                const auto suffix = info.suffix().toLower();
                if (info.isDir()) {
                    if (top && (suffix == "pretty" || suffix == "3dshapes") &&
                        info.canonicalFilePath().compare(excluded, Qt::CaseInsensitive) != 0)
                        pending.append(info.absoluteFilePath());
                    continue;
                }
                if ((top && suffix == "kicad_sym") || (suffix == "kicad_mod" &&
                    (top || current.endsWith(".pretty", Qt::CaseInsensitive)))) {
                    if (info.size() > maxBytes - bytes || libraries.size() >= 5000)
                        return false;
                    bytes += info.size();
                    libraries.append(info.absoluteFilePath());
                } else if ((suffix == "stp" || suffix == "step" || suffix == "wrl") &&
                           info.absoluteDir().dirName().endsWith(".3dshapes", Qt::CaseInsensitive)) {
                    models.insert(info.absoluteFilePath().toCaseFolded(), info.absoluteFilePath());
                }
            }
        }
        libraries.sort(Qt::CaseInsensitive);
        return true;
    }

    QString localModel(const QString &mod, QString reference) const {
        reference.replace('\\', '/');
        auto parent = QFileInfo(mod).absoluteDir();
        const bool inLibrary = parent.dirName().endsWith(".pretty", Qt::CaseInsensitive);
        if (inLibrary && !parent.cdUp()) return {};
        // Only relocate direct siblings of this library. A matching basename
        // does not make an absolute path or another variable project-local.
        if (reference.startsWith("${KIPRJMOD}/") || reference.startsWith("$(KIPRJMOD)/"))
            reference.remove(0, reference.indexOf('/') + 1);
        else if (inLibrary && reference.startsWith("../"))
            reference.remove(0, 3);
        if (reference.startsWith("./")) reference.remove(0, 2);
        if (reference.count('/') != 1 || reference.contains("${") || reference.contains("$(")) return {};
        const auto folder = reference.section('/', 0, 0);
        const auto file = reference.section('/', 1);
        if (!validName(folder) || !folder.endsWith(".3dshapes", Qt::CaseInsensitive) || !validName(file))
            return {};
        return models.value(parent.filePath(folder + '/' + file).toCaseFolded());
    }
};

struct Merged {
    int version = 0;
    qint64 modelBytes = 0;
    QStringList warnings;
    QMap<QString, QByteArray> symbols, footprints;
    QMap<QString, QString> models;
    QHash<QString, QString> modNames;
    QHash<QString, QString> parents;
    QSet<QString> localRefs;
    QString error;

    bool append(const Document &doc, const QString &path, const Folder &folder, const Job &job) {
        if (!doc.board && version && version != doc.version) {
            error = "符号库的 KiCad 文件版本不一致，请先在同一版本的 KiCad 中保存";
            return false;
        }
        if (!doc.board)
            version = doc.version;
        auto &records = doc.board ? footprints : symbols;
        for (const Item &entry : doc.items) {
            if (doc.board && !validName(entry.name)) {
                error = "封装名称不能作为文件名：" + entry.name.left(120);
                return false;
            }
            const auto key = doc.board ? entry.name.toCaseFolded() : entry.name;
            const auto span = entry.block.view(doc.data);
            QByteArray data(span.data(), span.size());
            if (doc.board) {
                for (auto it = entry.models.crbegin(); it != entry.models.crend(); ++it) {
                    const auto reference = it->value(doc.data);
                    const auto src = folder.localModel(path, reference);
                    if (src.isEmpty()) {
                        if (warnings.size() < 25)
                            warnings << entry.name + " · 未找到随库模型，保留原引用";
                        continue;
                    }
                    const auto file = QFileInfo(src).fileName();
                    const auto name = file.toCaseFolded();
                    if (!models.contains(name)) {
                        const auto len = QFileInfo(src).size();
                        if (len <= 0 || len > maxBytes || modelBytes + len > maxBytes * 4) {
                            error = "模型为空或合并体积超限：" + file;
                            return false;
                        }
                        modelBytes += len;
                        models.insert(name, src);
                    } else if (models.value(name) != src) {
                        QFile a(src), b(models.value(name));
                        if (a.size() != b.size() || !a.open(QIODevice::ReadOnly) || !b.open(QIODevice::ReadOnly)) {
                            error = "发现同名模型冲突：" + file;
                            return false;
                        }
                        for (qint64 left = a.size(); left > 0;) {
                            const auto amount = std::min<qint64>(left, 65536);
                            const auto bytes = a.read(amount);
                            if (bytes.size() != amount || bytes != b.read(amount)) {
                                error = "发现同名模型冲突：" + file;
                                return false;
                            }
                            left -= amount;
                        }
                    }
                    const auto destFile = QFileInfo(models.value(name)).fileName();
                    data.replace(it->begin - entry.block.begin, it->end - it->begin, quoted(modelRef(job, destFile)).toUtf8());
                }
                modNames.insert(key, entry.name);
                const QFileInfo dir(QFileInfo(path).absolutePath());
                if (dir.suffix().compare("pretty", Qt::CaseInsensitive) == 0)
                    localRefs.insert(dir.completeBaseName().toCaseFolded() + ':' + key);
            } else {
                if (!entry.parent.isEmpty())
                    parents.insert(key, entry.parent);
                if (!entry.footprint.empty()) {
                    const auto old = entry.footprint.value(doc.data).toCaseFolded();
                    const auto target = modNames.value(old.section(':', -1));
                    if (!target.isEmpty() && (!old.contains(':') || localRefs.contains(old)))
                        data.replace(entry.footprint.begin - entry.block.begin, entry.footprint.end - entry.footprint.begin,
                                     quoted(job.library + ':' + target).toUtf8());
                }
            }
            auto prior = records.constFind(key);
            if (prior != records.cend() && prior.value() != data) {
                error = QString("多个库中存在内容不同的同名%1：%2").arg(doc.board ? "封装" : "符号", entry.name);
                return false;
            }
            records.insert(key, data);
            if (records.size() > maxItems) {
                error = "合并的元件数量超限";
                return false;
            }
        }
        return true;
    }

    QJsonObject finish(const Job &job) {
        const auto base = QDir(job.output).filePath(job.library);
        if (!symbols.isEmpty()) {
            auto data = libraryHeader(version);
            // A derived symbol may sort before its parent. Write base symbols
            // first without recursive traversal of arbitrary inheritance chains.
            QSet<QString> emitted;
            for (auto it = symbols.cbegin(); it != symbols.cend(); ++it) {
                QStringList chain;
                QSet<QString> visiting;
                auto name = it.key();
                while (!name.isEmpty() && !emitted.contains(name)) {
                    if (visiting.contains(name) || !symbols.contains(name))
                        return failure("派生符号存在循环引用或缺少基符号：" + name.left(120));
                    visiting.insert(name);
                    chain.append(name);
                    name = parents.value(name);
                }
                while (!chain.isEmpty()) {
                    const auto child = chain.takeLast();
                    data += "  " + symbols.value(child) + '\n';
                    emitted.insert(child);
                }
            }
            if (!save(base + ".kicad_sym", data + ")\n"))
                return failure("无法写入合并符号库");
        }
        for (auto it = footprints.cbegin(); it != footprints.cend(); ++it) {
            const auto filename = modNames.value(it.key()) + ".kicad_mod";
            if (!save(base + ".pretty/" + filename, it.value() + '\n'))
                return failure("无法写入封装 " + filename);
        }
        for (const auto &source : std::as_const(models)) {
            QFile f(source);
            if (!f.open(QIODevice::ReadOnly) || f.size() > maxBytes)
                return failure("无法读取随库模型");
            const auto data = f.read(f.size());
            if (data.size() != f.size() || !save(base + ".3dshapes/" + QFileInfo(source).fileName(), data))
                return failure("无法复制随库模型");
        }
        int n = symbols.size() + footprints.size();
        return report(n, QString("已合并 %1 个符号、%2 个封装和 %3 个模型")
                          .arg(symbols.size()).arg(footprints.size()).arg(models.size()), warnings);
    }
};
} // namespace

QJsonObject mergeKiCad(const Job &job, const QString &inputDir) {
    if (!KiCad::validName(job.library) || !QDir(job.output).isAbsolute() || !QDir(job.output).exists() ||
        QFileInfo(job.output).isSymLink() || QFileInfo(job.output).isJunction())
        return KiCad::failure("请选择有效的 KiCad 输出目录和库名");
    Folder folder;
    if (!folder.collect(inputDir, job.output))
        return KiCad::failure("KiCad 输入目录不可用或超过合并限制（5000 个库文件、256 MiB）");
    if (folder.libraries.isEmpty())
        return KiCad::failure("未找到 KiCad 符号或封装");
    Merged result;
    // Collect local footprint names first so only local Footprint properties
    // are relinked. References to other system libraries remain untouched.
    for (bool board : {true, false}) {
        for (const auto &path : std::as_const(folder.libraries)) {
            if (path.endsWith(".kicad_mod", Qt::CaseInsensitive) != board)
                continue;
            Document doc;
            if (!doc.read(path))
                return KiCad::failure("无法解析 KiCad 库：" + QFileInfo(path).fileName());
            if (!result.append(doc, path, folder, job))
                return KiCad::failure(result.error);
        }
    }
    return result.finish(job);
}
} // namespace EdaCpp
