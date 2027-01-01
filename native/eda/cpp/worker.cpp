#include "worker.h"
#include "source.h"
#include "preview.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QThreadPool>
#include <cstdio>
#include <future>
#include <deque>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace EdaCpp {
namespace {
using Object = QJsonObject;
const QStringList formats{"kicad",
#ifdef Q_OS_WIN
                          "altium",
#endif
                          "cadence", "step", "obj", "source"};
Object error(const QString &msg) { return {{"ok", false}, {"message", msg}}; }

void send(Object event) {
    const auto bytes = QJsonDocument(event).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    std::fflush(stdout);
}
void progress(int done, int total, const QString &message) {
    send({{"type", "progress"}, {"done", done}, {"total", total}, {"message", message}});
}

Object inspect(const QString &path) {
    QFileInfo file(path);
    if (!file.isAbsolute() || !file.isFile() || file.isSymLink() || file.size() > 256LL * 1024 * 1024)
        return error("请选择不超过 256 MiB 的本地元件库文件");
    const auto ext = file.suffix().toLower();
    if (ext == "schlib" || ext == "pcblib") return inspectAltium(path);
    if (ext == "kicad_sym" || ext == "kicad_mod") return inspectKiCad(path);
    return error("不支持该文件格式");
}

Object merge(const Job &job, const QString &input) {
    const QDir dir(input);
    if (!dir.isAbsolute() || !dir.exists() || QFileInfo(input).isSymLink())
        return error("请选择有效的源目录");
    bool ad = false, kicad = false;
    for (const auto &item : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        const auto ext = item.suffix().toLower();
        if (item.isDir()) kicad |= ext == "pretty";
        else {
            ad |= ext == "schlib" || ext == "pcblib";
            kicad |= ext == "kicad_sym" || ext == "kicad_mod";
        }
    }
    if (ad && kicad) return error("源目录中同时存在 Altium 和 KiCad 库，请按格式分开合并");
    if (!ad && !kicad) return error("该目录中没有可合并的元件库");
    return ad ? mergeAltium(job, input) : mergeKiCad(job, input);
}

// Read only the paths verified against the user's selected library by EdaService.
// Never follow mtllib or other external references from a model.
QByteArray readAsset(const QString &path, const QString &suffix, qint64 limit) {
    const QFileInfo info(path);
    if (path.isEmpty() || !info.isAbsolute() || !info.isFile() || info.isSymLink() ||
        !path.endsWith(suffix, Qt::CaseInsensitive) || info.size() <= 0 || info.size() > limit)
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto data = file.read(limit + 1);
    return data.size() == info.size() && data.size() <= limit ? data : QByteArray{};
}

Object previewStep(const Object &request) {
    constexpr qsizetype limit = 48 * 1024 * 1024;
    const bool local = request.contains("input");
    QByteArray raw;
    if (local) {
        const auto path = request["input"].toString();
        const auto suffix = path.endsWith(".stp", Qt::CaseInsensitive) ? ".stp" : ".step";
        raw = readAsset(path, suffix, limit);
        if (raw.isEmpty()) return error("无法读取 STEP 文件，请检查文件是否存在且不超过 48 MiB");
    } else {
        const auto reason = fetchStepPreview(request["id"].toString(), raw);
        if (!reason.isEmpty()) return error(reason);
    }
    if (raw.size() > limit) return error("STEP 预览仅支持 48 MiB 以内的文件");
    if (raw.startsWith("\xEF\xBB\xBF")) raw.remove(0, 3);
    if (!raw.left(2048).contains("ISO-10303-21;") || !raw.right(2048).contains("END-ISO-10303-21;"))
        return error("文件不是完整的 STEP 文本模型，请检查文件格式和下载状态");

    // Each block is at most 1 MiB after Base64. Keep model bytes separate from
    // the executable worker source and below the engine's JSON line limit.
    constexpr qsizetype block = 768 * 1024;
    for (qsizetype i = 0; i < raw.size(); i += block)
        send({{"type", "stepChunk"}, {"index", int(i / block)},
              {"bytes", QString::fromLatin1(raw.mid(i, block).toBase64())}});
    return {{"ok", true}, {"stepSize", int(raw.size())}, {"origin", local ? "local" : "online"}};
}

Object preview(const Object &request) {
    const auto id = request["id"].toString();
    const bool model = request["model"].toBool();
    if (model && request["step"].toBool()) return previewStep(request);
    if (!request.contains("input")) {
        static const QRegularExpression valid(R"(\AC[1-9][0-9]{0,9}\z)");
        if (!valid.match(id).hasMatch()) return error("预览需要有效的立创料号");
        return previewPart(id, model);
    }
    const auto path = request["input"].toString();
    const auto sibling = request["sibling"].toString();
    Object response;
    if (model) {
        auto obj = readAsset(path, ".obj", 48 * 1024 * 1024);
        if (obj.isEmpty()) return error("无法读取 OBJ 文件，请检查文件是否存在且不超过 48 MiB");
        auto mtl = readAsset(sibling, ".mtl", 2 * 1024 * 1024);
        // Strip each file's BOM before the material and mesh streams are joined.
        if (obj.startsWith("\xef\xbb\xbf")) obj.remove(0, 3);
        if (mtl.startsWith("\xef\xbb\xbf")) mtl.remove(0, 3);
        if (!mtl.isEmpty()) mtl += '\n';
        response = previewObj(mtl + obj);
    } else {
        Part part;
        part.id = id;
        part.name = QFileInfo(path).completeBaseName().section('_', 0, -3);
        QStringList warnings;
        for (const auto &asset : {path, sibling}) {
            if (asset.isEmpty()) continue;
            const bool sym = asset.endsWith("_symbol_easyeda.json", Qt::CaseInsensitive);
            const auto data = readAsset(asset, sym ? "_symbol_easyeda.json" : "_footprint_easyeda.json",
                                        16 * 1024 * 1024);
            const auto body = QJsonDocument::fromJson(data).object()["result"].toObject().value("dataStr");
            Part parsed = part;
            const auto reason = parseGeometry(parsed, body, sym, warnings);
            if (reason.isEmpty()) {
                part = std::move(parsed);
            } else {
                if (asset == path) return error("无法解析所选的 EasyEDA 源文件 · " + reason);
                warnings << reason;
            }
        }
        response = previewGeometry(part, warnings);
    }
    response["origin"] = "local";
    return response;
}

Object convert(const Job &job, const QString &format, const QJsonArray &input, int parallel, bool cache) {
    if (!hasAltium && format == "altium") return error(altiumUnavailable);
    if (!formats.contains(format) || input.isEmpty() || input.size() > 1000)
        return error("请选择导出格式和 1 至 1000 个料号");
    if ((format == "altium" && !job.symbol && !job.footprint) ||
        ((format == "kicad" || format == "cadence") && !job.model && !job.symbol && !job.footprint))
        return error("请至少选择一种有效的导出内容");

    const bool library = format == "kicad" || format == "altium" || format == "cadence";
    static const QRegularExpression validId(R"(\AC[1-9][0-9]{0,9}\z)");
    QSet<QString> seen;
    QStringList ids, failed, errors, warnings;
    for (const auto &value : input) {
        const auto id = value.toString().toUpper().trimmed();
        if (!validId.match(id).hasMatch() || seen.contains(id)) return error("料号重复或格式有误");
        seen.insert(id);
        ids.append(id);
    }
    const int total = ids.size();
    progress(0, total, "正在获取元件数据");
    QList<Part> parts;
    qint64 retained = 0;
    // Bound both in-flight requests and retained model data. Write in input order even
    // when the service returns a later request first.
    QThreadPool pool;
    pool.setMaxThreadCount(parallel);
    std::deque<std::future<Download>> queue;
    int next = 0;
    for (int i = 0; i < total; ++i) {
        while (next < total && int(queue.size()) < parallel) {
            auto task = std::make_shared<std::packaged_task<Download()>>(
                [job, format, id = ids.at(next++)] { return fetch(job, format, id); });
            queue.emplace_back(task->get_future());
            pool.start([task] { (*task)(); });
        }
        const auto &id = ids.at(i);
        auto result = queue.front().get();
        queue.pop_front();
        if (library && result.error.isEmpty() && retained + result.bytes > 320LL * 1024 * 1024)
            result.error = "本批模型或几何数据过大，请分批导出";
        if (!result.error.isEmpty()) {
            failed.append(id);
            if (errors.size() < 100) errors.append(id + " · " + result.error);
        } else {
            if (library) {
                retained += result.bytes;
                parts.append(std::move(result.part));
            }
            for (const auto &note : result.warnings)
                if (warnings.size() < 100) warnings.append(id + " · " + note);
        }
        progress(i + 1, total, id + (result.error.isEmpty() ? (library ? " 已解析" : " 已下载") : " 获取失败"));
    }
    if (!parts.isEmpty()) {
        progress(total, total, "正在生成元件库");
        const auto report = format == "kicad" ? writeKiCad(job, parts) :
                            format == "altium" ? writeAltium(job, parts) : writeCadence(job, parts);
        if (cache && job.symbol && job.footprint && report["ok"].toBool()) {
            // Bounded, optional cache for reopening the exact geometry supplied to the writers.
            qsizetype remaining = 12 * 1024 * 1024;
            for (const auto &p : std::as_const(parts)) {
                if (remaining <= 0) break;
                auto geometry = previewGeometry(p);
                if (!geometry["ok"].toBool()) continue;
                geometry["type"] = "exportGeometry";
                geometry["id"] = p.id;
                const auto line = QJsonDocument(geometry).toJson(QJsonDocument::Compact);
                remaining -= line.size();
                if (remaining < 0 || line.size() >= 4 * 1024 * 1024) continue;
                std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
                std::fputc('\n', stdout);
            }
        }
        for (const auto &item : report["warnings"].toArray()) warnings.append(item.toString().left(500));
        for (const auto &item : report["failed"].toArray()) failed.append(item.toString());
        if (!report["ok"].toBool()) {
            errors.prepend(report["message"].toString());
            if (!report["success"].toInt() || report["failed"].toArray().isEmpty())
                for (const auto &p : parts) failed.append(p.id);
        }
    }
    failed.removeDuplicates();
    warnings.removeDuplicates();
    const int success = total - failed.size();
    auto message = QString("成功 %1 项，失败 %2 项").arg(success).arg(failed.size());
    if (!errors.isEmpty()) message += "。" + errors.first().left(180);
    else if (!warnings.isEmpty()) message += "。" + warnings.first().left(180);
    return {{"ok", failed.isEmpty()}, {"success", success}, {"total", total}, {"failed", failed.size()},
            {"failedIds", QJsonArray::fromStringList(failed)}, {"message", message},
            {"warnings", QJsonArray::fromStringList(warnings.mid(0, 100))},
            {"errors", QJsonArray::fromStringList(errors)}};
}

Object dispatch(const Object &request) {
    const auto action = request["action"].toString();
    const auto input = request["input"].toString();
    if (action == "info")
        return {{"ok", true}, {"protocol", 1}, {"engine", "WaveTrace C++"}, {"cadenceAvailable", cadenceAvailable({})},
                {"formats", QJsonArray::fromStringList(formats)}};
    if (action == "search") return search(request["keyword"].toString());
    if (action == "metadata") return lookupMetadata(request["ids"].toArray(), send);
    if (action == "inspect") return inspect(input);
    if (action == "partPreview") return preview(request);
    if (action != "export" && action != "merge") return error("未知的元件操作");
    Job job;
    job.output = request["output"].toString();
    job.library = request["library"].toString("WaveTrace").trimmed();
    job.cadenceRoot = request["cadenceRoot"].toString();
    job.symbol = request["symbol"].toBool();
    job.footprint = request["footprint"].toBool();
    job.merge = request["merge"].toBool(true);
    job.model = request["model"].toBool();
    job.english = request["english"].toBool();
    const QDir dir(job.output);
    if (!dir.isAbsolute() || !dir.exists() || dir.isRoot() || QFileInfo(job.output).isSymLink() ||
        !dir.isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System))
        return error("输出目录必须为空");
    static const QRegularExpression validName(
        R"(\A(?!(?:CON|PRN|AUX|NUL|COM\d|LPT\d)(?:\.|\z))(?!\.)[\p{L}\p{N}_. -]{1,64}(?<!\.)\z)",
        QRegularExpression::CaseInsensitiveOption);
    if (!validName.match(job.library).hasMatch()) return error("无效的库名");
    if (action == "merge") return merge(job, input);
    return convert(job, request["format"].toString(), request["ids"].toArray(),
                   qBound(1, request["parallel"].toInt(2), 6), request["cacheGeometry"].toBool());
}
} // namespace

int runWorker() {
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    Object reply;
    try {
        QFile in;
        if (!in.open(stdin, QIODevice::ReadOnly)) return 2;
        const auto data = in.readLine(1024 * 1024 + 1);
        const auto doc = QJsonDocument::fromJson(data);
        reply = doc.isObject() ? dispatch(doc.object()) : error("无效的元件请求");
    } catch (const std::exception &) {
        reply = error("转换资源不足或输入数据无效，请尝试分批处理");
    }
    reply["type"] = "result";
    send(reply);
    return 0;
}
} // namespace EdaCpp
