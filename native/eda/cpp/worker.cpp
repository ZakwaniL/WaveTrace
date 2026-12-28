#include "worker.h"
#include "source.h"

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

Object convert(const Job &job, const QString &format, const QJsonArray &input, int parallel) {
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
                   qBound(1, request["parallel"].toInt(2), 6));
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
