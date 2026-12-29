#include "library.h"
#include "session/session.h"
#include <QSaveFile>
#include <QXmlStreamReader>
#include <algorithm>
#ifdef Q_OS_WIN
#include <windows.h>
#include <msopc.h>
#include <wrl/client.h>
#elif defined(Q_OS_MACOS)
#include <QElapsedTimer>
#include <QProcess>
#include <QProcessEnvironment>
#endif

namespace EdaLibrary {
namespace {
constexpr int maxParts = 1000, maxIndex = 3000;
constexpr int fileLimit = 8 * 1024 * 1024;

QJsonObject response(bool ok, const QString &message, const QJsonArray &items = {}) {
    return {{"ok", ok}, {"message", message}, {"items", items}};
}

// 料号两端允许汉字及商城链接中的分隔符，不截取英文型号内部的 C 和数字。
QStringList partIds(const QString &text, bool identified = false) {
    static const QRegularExpression pattern(R"((?<![a-zA-Z0-9])[Cc][1-9][0-9]{0,9}(?![a-zA-Z0-9]))");
    QStringList ids;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext() && ids.size() <= maxParts) {
        const auto match = matches.next();
        if (identified || match.capturedLength() >= 3)
            ids.append(match.captured().toUpper());
    }
    return ids;
}

QString column(QString name) {
    static const QRegularExpression punctuation(R"([\s_.:/()#\-（）]+)");
    static const QHash<QString, QString> names = {
        {"id", "id"}, {"lcsc", "id"}, {"lcscid", "id"}, {"lcscpart", "id"}, {"lcscpartid", "id"},
        {"lcscpartnumber", "id"}, {"lcscpartno", "id"}, {"lcscnumber", "id"}, {"lcsccode", "id"},
        {"lcsccatalog", "id"}, {"lcscsupplierpart", "id"}, {"供货商编号", "id"},
        {"supplierpart", "id"}, {"supplierpartnumber", "id"}, {"productcode", "id"}, {"立创编号", "id"},
        {"立创商城编号", "id"}, {"立创商城料号", "id"}, {"立创料号", "id"}, {"物料编号", "id"},
        {"商品编号", "id"}, {"商品编码", "id"}, {"供应商编号", "id"}, {"供应商料号", "id"},
        {"料号", "id"}, {"编号", "id"}, {"lcsc编号", "id"}, {"嘉立创编号", "id"}, {"元件编号", "id"},
        {"lcscpart立创编号", "id"}, {"立创编号lcsc", "id"}, {"lcsclcscpart", "id"},
        {"name", "name"}, {"mpn", "name"}, {"model", "name"}, {"manufacturerpartnumber", "name"},
        {"manufacturerpart", "name"}, {"manufacturepartnumber", "name"}, {"mfrpart", "name"},
        {"catalog", "catalog"}, {"category", "catalog"}, {"产品目录", "catalog"}, {"商品目录", "catalog"},
        {"型号", "name"}, {"物料名称", "name"}, {"元件型号", "name"}, {"商品型号", "name"},
        {"商品名称", "name"}, {"产品型号", "name"}, {"名称", "name"}, {"制造商料号", "name"},
        {"value", "value"}, {"comment", "value"}, {"参数", "value"}, {"值", "value"},
        {"package", "package"}, {"packagecase", "package"}, {"footprint", "package"},
        {"封装", "package"}, {"封装规格", "package"}, {"封装名称", "package"},
        {"brand", "brand"}, {"manufacturer", "brand"}, {"manufacture", "brand"}, {"mfr", "brand"},
        {"品牌", "brand"}, {"厂商", "brand"}, {"制造商", "brand"}, {"生产厂家", "brand"},
        {"description", "description"}, {"desc", "description"}, {"描述", "description"},
        {"规格", "description"}, {"商品描述", "description"}, {"备注", "description"},
        {"位号", "ref"}, {"designator", "ref"}, {"designators", "ref"}, {"reference", "ref"},
        {"ref", "ref"}, {"refs", "ref"}, {"refdes", "ref"}, {"references", "ref"}};
    name = name.trimmed().toLower().remove(punctuation);
    return names.value(name);
}

// Only fall back to generic ID columns when the table has no explicit LCSC field.
QString listColumn(const QString &text) {
    const auto name = column(text);
    if (name == "id" && (text.contains("立创") || text.contains("lcsc", Qt::CaseInsensitive)))
        return "lcsc";
    return name;
}

struct ListBuilder {
    QJsonArray items;
    QHash<QString, int> positions;
    QStringList header;
    QString error;
    int skipped = 0, rows = 0;

    void add(const QString &id, const QJsonObject &fields = {}) {
        if (!error.isEmpty())
            return;
        const int index = positions.value(id, -1);
        if (index == -1 && items.size() == maxParts) {
            error = "一次最多导入 1000 种料号，请分批导入";
            return;
        }
        QJsonObject item = index < 0 ? QJsonObject{{"id", id}} : items.at(index).toObject();
        for (const auto key : {"catalog", "name", "package", "brand", "description"}) {
            if (!item[key].toString().isEmpty())
                continue;
            QString value = fields[key].toString().trimmed();
            if (value.isEmpty() && QString::fromLatin1(key) == "description")
                value = fields["value"].toString().trimmed();
            item[key] = value.left(QString::fromLatin1(key) == "description" ? 512 : 160);
        }
        if (index < 0) {
            positions.insert(id, items.size());
            items.append(item);
        } else
            items[index] = item;
    }

    void collect(const QString &text, const QJsonObject &fields = {}) {
        const bool structured = !fields.isEmpty();
        QStringList ids = partIds(text, structured);
        if (ids.size() > maxParts) {
            error = "单个单元格中的料号超过 1000 个，请分批导入";
            return;
        }
        ids.removeDuplicates();
        if (ids.isEmpty() && structured)
            ++skipped;
        for (const auto &id : ids)
            add(id, fields);
    }

    void row(const QStringList &cells) {
        if (cells.isEmpty() || (cells.size() == 1 && cells.first().trimmed().isEmpty()))
            return;
        if (++rows > 50000) {
            error = "表格超过 50000 行，请分批导入";
            return;
        }
        if (header.isEmpty()) {
            QStringList keys;
            for (const auto &c : cells)
                keys << listColumn(c);
            if (keys.contains("lcsc")) {
                keys.replaceInStrings(QRegularExpression("^id$"), QString());
                keys.replaceInStrings(QRegularExpression("^lcsc$"), "id");
            }
            if (keys.contains("id") || keys.contains("ref")) {
                header = keys;
                return;
            }
            // 无表头时只识别明确的 C 号。
            for (const auto &cell : cells)
                collect(cell);
            return;
        }
        QJsonObject fields;
        for (int i = 0; i < std::min(header.size(), cells.size()); ++i) {
            const auto &key = header[i];
            if (key.isEmpty() || key == "ref")
                continue;
            if (key == "id" && !partIds(cells[i], true).isEmpty()) {
                const auto old = partIds(fields[key].toString(), true);
                if (!old.isEmpty() && old != partIds(cells[i], true)) {
                    error = QString("第 %1 行的料号列相互冲突，请核对后重试").arg(rows);
                    return;
                }
                fields[key] = cells[i];
            }
            else if (fields[key].toString().isEmpty())
                fields[key] = cells[i];
        }
        collect(fields["id"].toString(), fields);
    }

    QJsonObject finish() const {
        if (!error.isEmpty())
            return response(false, error);
        if (items.isEmpty()) {
            if (header.contains("ref") && !header.contains("id"))
                return response(false, "表格只有位号，没有立创料号列，请添加 LCSC Part 或立创编号列");
            return response(false, "未找到有效立创料号，请检查编号是否为 C 加数字");
        }
        QString message = QString("识别到 %1 种料号").arg(items.size());
        if (skipped)
            message += QString("，已跳过 %1 行无效数据").arg(skipped);
        return response(true, message, items);
    }
};

void jsonRows(const QJsonValue &value, ListBuilder &builder, int depth = 0) {
    if (depth > 8 || !builder.error.isEmpty())
        return;
    if (value.isArray()) {
        for (const auto &entry : value.toArray())
            jsonRows(entry, builder, depth + 1);
    } else if (value.isObject()) {
        const auto object = value.toObject();
        for (const auto *key : {"items", "parts", "components", "bom", "data", "list"}) {
            if (object[key].isArray() || object[key].isObject()) {
                jsonRows(object[key], builder, depth + 1);
                return;
            }
        }
        QJsonObject fields;
        for (auto it = object.begin(); it != object.end(); ++it) {
            const auto key = listColumn(it.key());
            const auto v = it.value();
            if (key.isEmpty() || (!v.isString() && !v.isDouble())) continue;
            const auto text = v.toVariant().toString();
            if (key == "lcsc" && fields.contains(key)) {
                if (text.trimmed().isEmpty()) continue;
                if (!fields[key].toString().trimmed().isEmpty() &&
                    partIds(fields[key].toString(), true) != partIds(text, true)) {
                    builder.error = "JSON 中的立创料号相互冲突，请核对后重试";
                    return;
                }
            }
            fields[key] = text;
        }
        if (fields.contains("lcsc")) fields["id"] = fields.take("lcsc");
        builder.collect(fields["id"].toString(), fields);
    } else if (value.isString())
        builder.collect(value.toString());
}

void delimited(const QString &text, ListBuilder &builder) {
    // Excel 和 KiCad 导出可能用制表符或分号分列，带引号的字段允许逗号及换行。
    const auto first = text.section('\n', 0, 0, QString::SectionSkipEmpty);
    const QChar delimiter = first.contains('\t') ? '\t' : first.count(';') > first.count(',') ? ';' : ',';
    QStringList row;
    QString field;
    bool quoted = false;
    for (qsizetype i = 0; i <= text.size() && builder.error.isEmpty(); ++i) {
        const QChar ch = i == text.size() ? QChar('\n') : text.at(i);
        if (quoted) {
            if (ch != '"')
                field += ch;
            else if (i + 1 < text.size() && text.at(i + 1) == '"') {
                field += ch;
                ++i;
            } else
                quoted = false;
        } else if (ch == '"' && field.isEmpty())
            quoted = true;
        else if (ch == delimiter || ch == '\n' || ch == '\r') {
            row.append(field);
            field.clear();
            if (ch != delimiter) {
                builder.row(row);
                row.clear();
                if (ch == '\r' && i + 1 < text.size() && text.at(i + 1) == '\n')
                    ++i;
            } else if (row.size() >= 512) {
                if (builder.header.isEmpty()) {
                    builder.row(row);
                    row.clear();
                } else
                    builder.error = "表格列数过多，最多支持 512 列";
            }
        } else
            field += ch;
    }
    if (quoted)
        builder.error = "表格中的双引号未闭合，请检查格式";
}

#ifdef Q_OS_WIN
// 通过 Windows OPC 读取 XLSX 的已知部件。只读取缓存的单元格值，不执行公式或访问外链。
using Microsoft::WRL::ComPtr;
struct ComScope {
    HRESULT state = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ComScope() {
        if (SUCCEEDED(state))
            CoUninitialize();
    }
};

QByteArray readPart(IOpcFactory *factory, IOpcPartSet *parts, const wchar_t *name) {
    ComPtr<IOpcPartUri> uri;
    ComPtr<IOpcPart> part;
    ComPtr<IStream> data;
    if (FAILED(factory->CreatePartUri(name, uri.GetAddressOf())) ||
        FAILED(parts->GetPart(uri.Get(), part.GetAddressOf())) ||
        FAILED(part->GetContentStream(data.GetAddressOf())))
        return {};
    QByteArray bytes;
    char chunk[32768];
    while (bytes.size() <= 2 * fileLimit) {
        ULONG received = 0;
        if (FAILED(data->Read(chunk, sizeof(chunk), &received)))
            break;
        if (!received)
            return bytes;
        bytes.append(chunk, received);
    }
    return {};
}

#elif defined(Q_OS_MACOS)
// Read just the two known XLSX members to stdout. Never extract paths from
// the archive onto disk, execute formulas, or inherit user unzip options.
QByteArray readPart(const QString &path, const QString &name) {
    QProcess zip;
    QProcessEnvironment env;
    env.insert("PATH", "/usr/bin:/bin");
    zip.setProcessEnvironment(env);
    zip.setStandardInputFile(QProcess::nullDevice());
    zip.setStandardErrorFile(QProcess::nullDevice());
    QElapsedTimer elapsed;
    elapsed.start();
    zip.start("/usr/bin/unzip", {"-p", "-P", "", QFileInfo(path).absoluteFilePath(), name});
    if (!zip.waitForStarted(2000)) return {};
    QByteArray data;
    while (zip.state() != QProcess::NotRunning) {
        zip.waitForReadyRead(100);
        data += zip.readAllStandardOutput();
        if (data.size() > 2 * fileLimit || elapsed.elapsed() > 5000) {
            zip.kill();
            zip.waitForFinished(1000);
            return {};
        }
    }
    data += zip.readAllStandardOutput();
    if (zip.exitStatus() != QProcess::NormalExit || zip.exitCode() || data.size() > 2 * fileLimit)
        return {};
    return data;
}
#endif

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
QJsonObject spreadsheet(const QString &path) {
#ifdef Q_OS_WIN
    ComScope scope;
    ComPtr<IOpcFactory> factory;
    ComPtr<IStream> source;
    ComPtr<IOpcPackage> package;
    ComPtr<IOpcPartSet> parts;
    const auto filename = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath()).toStdWString();
    if (FAILED(CoCreateInstance(__uuidof(OpcFactory), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IOpcFactory),
                                reinterpret_cast<void **>(factory.GetAddressOf()))) ||
        FAILED(factory->CreateStreamOnFile(filename.c_str(), OPC_STREAM_IO_READ, nullptr, FILE_ATTRIBUTE_NORMAL,
                                            source.GetAddressOf())) ||
        FAILED(factory->ReadPackageFromStream(source.Get(), OPC_READ_DEFAULT, package.GetAddressOf())) ||
        FAILED(package->GetPartSet(parts.GetAddressOf())))
        return response(false, "无法读取 XLSX，请检查文件是否加密或另存为 CSV");
    const auto strings = readPart(factory.Get(), parts.Get(), L"/xl/sharedStrings.xml");
    const auto data = readPart(factory.Get(), parts.Get(), L"/xl/worksheets/sheet1.xml");
#else
    if (!QFileInfo(path).isFile() || !QFileInfo("/usr/bin/unzip").isExecutable())
        return response(false, "无法读取 XLSX，请将 BOM 另存为 CSV 后导入");
    const auto strings = readPart(path, "xl/sharedStrings.xml");
    const auto data = readPart(path, "xl/worksheets/sheet1.xml");
#endif
    const auto invalid = response(false, "工作表格式异常或过大，请将 BOM 单独另存为 CSV");
    QStringList shared;
    if (!strings.isEmpty()) {
        QXmlStreamReader xml(strings);
        QString value;
        while (!xml.atEnd()) {
            if (xml.readNext() == QXmlStreamReader::DTD || shared.size() > 200000)
                return invalid;
            if (xml.isStartElement() && xml.name() == u"si")
                value.clear();
            if (xml.isStartElement() && xml.name() == u"t")
                value += xml.readElementText();
            if (xml.isEndElement() && xml.name() == u"si")
                shared << value;
        }
        if (xml.hasError())
            return invalid;
    }
    if (data.isEmpty())
        return response(false, "未能读取 XLSX 的 sheet1，请另存为 CSV");
    QXmlStreamReader xml(data);
    ListBuilder builder;
    QStringList row;
    QString cell;
    bool indexed = false;
    int index = 0;
    qsizetype chars = 0;
    while (!xml.atEnd() && builder.error.isEmpty()) {
        if (xml.readNext() == QXmlStreamReader::DTD)
            return invalid;
        if (xml.isStartElement()) {
            if (xml.name() == u"row") {
                row.clear();
                index = 0;
            } else if (xml.name() == u"c") {
                indexed = xml.attributes().value("t") == u"s";
                cell.clear();
                const auto ref = xml.attributes().value("r");
                if (!ref.isEmpty()) {
                    index = 0;
                    for (const auto ch : ref) {
                        if (ch < 'A' || ch > 'Z')
                            break;
                        index = index * 26 + ch.unicode() - 'A' + 1;
                        if (index > 512)
                            return invalid;
                    }
                    --index;
                }
            } else if (xml.name() == u"t" || xml.name() == u"v")
                cell += xml.readElementText();
        } else if (xml.isEndElement() && xml.name() == u"c") {
            if (indexed) {
                bool ok = false;
                int key = cell.toInt(&ok);
                if (!ok || key < 0 || key >= shared.size())
                    return invalid;
                cell = shared.at(key);
            }
            chars += cell.size();
            if (index < 0 || index >= 512 || chars > 2 * fileLimit)
                return invalid;
            while (row.size() <= index)
                row.append(QString());
            row[index++] = cell;
        } else if (xml.isEndElement() && xml.name() == u"row")
            builder.row(row);
    }
    if (xml.hasError())
        return invalid;
    auto result = builder.finish();
    result["message"] = QString("工作表 sheet1 · ") + result["message"].toString();
    return result;
}
#endif

QString csvField(QString value) {
    // 电子表格即使在带引号的字段中也会识别公式。
    const auto trimmed = value.trimmed();
    if ((!trimmed.isEmpty() && QStringLiteral("=+-@＝＋－＠").contains(trimmed.front())) ||
        value.startsWith('\t') || value.startsWith('\r') || value.startsWith('\n'))
        value.prepend('\'');
    return '"' + value.replace('"', "\"\"") + '"';
}

QJsonObject writeList(const QString &path, const QJsonArray &items, bool index) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (items.isEmpty() || items.size() > (index ? maxIndex : maxParts))
        return response(false, "没有可导出的条目，或条目数超出上限");
    QByteArray data;
    const QStringList keys = index
        ? QStringList{"name", "kind", "id", "path", "size", "modified"}
        : QStringList{"id", "catalog", "name", "brand", "package", "description"};
    if (suffix == "json") {
        QJsonArray rows;
        for (const auto &v : items) {
            const auto source = v.toObject();
            QJsonObject row;
            for (const auto &key : keys)
                if (source.contains(key)) row[key] = source.value(key);
            rows.append(row);
        }
        data = QJsonDocument(rows).toJson(QJsonDocument::Indented);
    } else if (suffix == "txt" && !index) {
        for (const auto &v : items) {
            const auto id = v.toObject()["id"].toString().toUpper();
            if (partIds(id, true) != QStringList{id})
                return response(false, "存在无效料号，未写入清单");
            data += id.toUtf8() + "\r\n";
        }
    } else if (suffix == "csv") {
        data = QByteArray("\xef\xbb\xbf") + (index ? "名称,类型,立创编号,相对路径,字节数,修改时间\r\n"
                                                  : "立创料号,产品目录,型号,品牌,封装,描述\r\n");
        for (const auto &v : items) {
            const auto obj = v.toObject();
            QStringList row;
            for (const auto &key : keys)
                row.append(csvField(obj[key].toVariant().toString()));
            data += row.join(',').toUtf8() + "\r\n";
        }
    } else
        return response(false, "不支持的导出文件格式");
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        return response(false, "无法保存文件 · " + file.errorString());
    return response(true, QString("已导出 %1 项").arg(items.size()));
}

// KiCad 符号中还会嵌套子单元。仅索引库的直接子符号以及符号的直接属性。
using Entries = QList<QPair<QString, QString>>;
Entries kiEntries(const QByteArray &bytes, bool footprint) {
    static const QRegularExpression token(
        R"rx(;[^\r\n]*|#[^\r\n]*|"(?:[^"\\]++|\\.)*"|[()]|[^()\s"]++)rx");
    const QString text = QString::fromUtf8(bytes);
    auto tokens = token.globalMatch(text);
    const int level = footprint ? 1 : 2;
    int depth = 0, position = 0;
    bool property = false;
    QString name, id;
    Entries result;
    while (tokens.hasNext() && result.size() <= maxIndex) {
        const auto match = tokens.next();
        auto value = match.capturedView();
        if (value.startsWith(';') || value.startsWith('#'))
            continue;
        if (value == u"(") {
            ++depth;
            position = 0;
            property = false;
        } else if (value == u")") {
            if (depth == level && !name.isEmpty()) {
                result.append({name, id});
                name.clear();
                id.clear();
            }
            --depth;
            position = -1;
        } else if (position >= 0) {
            if (value.startsWith('"') && value.size() >= 2)
                value = value.sliced(1, value.size() - 2);
            if (depth == level) {
                if (position == 0 &&
                    !(footprint ? (value == u"footprint" || value == u"module") : value == u"symbol"))
                    position = -2;
                if (position == 1)
                    name = value.left(256).toString().replace("\\\"", "\"").replace("\\\\", "\\");
            } else if (depth == level + 1 && !name.isEmpty()) {
                if (position == 0)
                    property = value == u"property";
                if (position == 1 && property)
                    property = column(value.toString()) == "id";
                if (position == 2 && property)
                    id = partIds(value.toString(), true).value(0);
            }
            ++position;
        }
    }
    return result;
}

QString kindOf(const QString &ext) {
    static const QHash<QString, QString> kinds = {
        {"kicad_sym", "KiCad 符号"}, {"kicad_mod", "KiCad 封装"}, {"lib", "LIB"},
        {"schlib", "Altium 符号"}, {"pcblib", "Altium 封装"}, {"intlib", "Altium 集成库"},
        {"olb", "Cadence 符号"}, {"dra", "Cadence 封装"}, {"psm", "Cadence 封装"}, {"pad", "Cadence 焊盘"},
        {"step", "STEP"}, {"stp", "STEP"}, {"obj", "OBJ"}, {"mtl", "MTL"}, {"wrl", "VRML"}, {"json", "JSON"}};
    return kinds.value(ext);
}
} // namespace

QJsonObject parseText(const QString &text) {
    if (text.size() > fileLimit)
        return response(false, "文本超过 8 MiB，请分批导入");
    QString input = text;
    if (input.startsWith(QChar::ByteOrderMark))
        input.remove(0, 1);
    ListBuilder builder;
    const auto trimmed = QStringView(input).trimmed();
    if (trimmed.startsWith('{') || trimmed.startsWith('[')) {
        const auto doc = QJsonDocument::fromJson(input.toUtf8());
        if (doc.isNull())
            return response(false, "JSON 格式有误，请检查文件内容");
        jsonRows(doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()), builder);
    } else
        delimited(input, builder);
    return builder.finish();
}

QJsonObject importList(const QString &path) {
    QFile file(path);
    if (file.size() > fileLimit)
        return response(false, "文件超过 8 MiB，请分批导入");
    const auto ext = QFileInfo(path).suffix().toLower();
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    if (ext == "xlsx")
        return spreadsheet(path);
#endif
    if (ext == "xls" || ext == "xlsx")
        return response(false, "请将表格另存为 CSV 后再导入");
    if (!file.open(QIODevice::ReadOnly))
        return response(false, "无法读取文件 · " + file.errorString());
    const auto bytes = file.read(fileLimit + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > fileLimit)
        return response(false, "无法完整读取文件，请检查文件大小");
    if (bytes.startsWith("\xff\xfe") || bytes.startsWith("\xfe\xff")) {
        QStringDecoder decoder(QStringDecoder::Utf16);
        return parseText(decoder.decode(bytes));
    }
    if (bytes.contains('\0'))
        return response(false, "请选择文本清单或 BOM 文件");
    return parseText(bytes.isValidUtf8() ? QString::fromUtf8(bytes) : decodeText(bytes, "GB18030"));
}

QJsonObject exportList(const QString &path, const QJsonArray &items) {
    return writeList(path, items, false);
}

QJsonObject exportIndex(const QString &path, const QJsonArray &items) {
    return writeList(path, items, true);
}

QJsonObject scan(const QString &directory) {
    const QFileInfo root(directory);
    if (directory.isEmpty() || !root.isDir() || !root.isReadable() || root.isSymLink() || root.isJunction())
        return response(false, "请选择可读的本地库目录");
    const QDir base(root.absoluteFilePath());
    QStringList pending{base.absolutePath()};
    QJsonArray items;
    int visited = 0;
    qint64 budget = 4 * fileLimit;
    bool limited = false, fallback = false;
    while (!pending.isEmpty() && !limited) {
        QDirIterator it(pending.takeLast(), QDir::AllEntries | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        while (it.hasNext()) {
            const auto info = it.nextFileInfo();
            if (++visited > 20000 || items.size() >= maxIndex) {
                limited = true;
                break;
            }
            if (info.isSymLink() || info.isJunction() || !info.isReadable())
                continue;
            if (info.isDir()) {
                if (info.fileName().startsWith("WaveTrace-backup-") || info.fileName().startsWith(".wt-append-"))
                    continue;
                pending.append(info.absoluteFilePath());
                continue;
            }
            const auto ext = info.suffix().toLower();
            const auto kind = kindOf(ext);
            if (!info.isFile() || kind.isEmpty())
                continue;
            const auto relative = base.relativeFilePath(info.absoluteFilePath());
            const auto modified = info.lastModified().toString("yyyy-MM-dd HH:mm:ss");
            Entries entries;
            if (ext == "kicad_sym" || ext == "kicad_mod") {
                QFile file(info.absoluteFilePath());
                if (info.size() <= std::min<qint64>(budget, fileLimit) && file.open(QIODevice::ReadOnly)) {
                    const auto bytes = file.read(info.size());
                    budget -= bytes.size();
                    entries = kiEntries(bytes, ext == "kicad_mod");
                }
                if (entries.isEmpty())
                    fallback = true;
            }
            if (entries.isEmpty())
                entries.append({info.completeBaseName(), {}});
            for (const auto &entry : entries) {
                if (items.size() >= maxIndex) {
                    limited = true;
                    break;
                }
                auto id = entry.second.isEmpty() ? partIds(entry.first).value(0) : entry.second;
                if (id.isEmpty() && entries.size() == 1)
                    id = partIds(info.completeBaseName()).value(0);
                items.append(QJsonObject{{"path", relative}, {"name", entry.first}, {"kind", kind},
                                         {"id", id}, {"size", info.size()}, {"modified", modified}});
            }
            if (limited)
                break;
        }
    }
    QString message = QString("已索引 %1 项").arg(items.size());
    if (limited)
        message += "，已达扫描上限，请缩小目录范围";
    if (fallback)
        message += "，部分 KiCad 库仅显示文件信息";
    return response(true, message, items);
}
} // namespace EdaLibrary
