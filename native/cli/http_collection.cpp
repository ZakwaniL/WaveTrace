#include "http_collection.h"
#include "ipc.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <cstdio>

namespace WtCli {
namespace {
QJsonObject failure(const QString &message) {
    return {{"ok",false},{"error",message}};
}
} // namespace

QJsonObject runCollection(const QString &window, const QString &path, bool dryRun) {
    QFile file(path);
    if (path == "-" ? !file.open(stdin, QIODevice::ReadOnly) :
        !QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        return failure("无法打开集合文件或标准输入");
    constexpr int limit = 512 * 1024;
    const auto bytes = file.read(limit + 1);
    if (bytes.size() > limit || file.error() != QFileDevice::NoError)
        return failure("无法读取集合或输入超过 512 KiB");
    const auto doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject() && !doc.isArray())
        return failure("需要 WaveTrace 请求数组、集合对象或 Postman v2.1 集合");
    // 同 Web 编辑器共用导入和字段检查。预检阶段不执行脚本，也不发送请求。
    const QJsonObject spec = doc.isArray() ? QJsonObject{{"items", doc.array()}} : doc.object();
    const auto plan = call(window, {{"cmd","http"},{"prepareCollection",true},{"request",spec}}, 7500);
    if (!plan["ok"].toBool())
        return failure(plan["error"].toString("集合预检失败"));
    const auto items = plan["items"].toArray();
    const auto rows = plan["rows"].toArray();
    const auto total = rows.size() * items.size();
    if (rows.isEmpty() || rows.size() > 100 || items.isEmpty() || items.size() > 80 || total > 500)
        return failure("每批限 1 到 80 个请求、1 到 100 轮，合计不超过 500 次");
    if (dryRun) {
        // 仅列出步骤特征，不回显 URL、脚本、文件、变量及可能含敏感值的请求名。
        QJsonArray summary;
        for (const auto &value : items) {
            const auto item = value.toObject();
            summary.append(QJsonObject{{"index",summary.size()+1},{"method",item["method"]},
                                       {"critical",item["critical"].toBool()},
                                       {"preScript",!item["preScript"].toString().trimmed().isEmpty()},
                                       {"testScript",!item["testScript"].toString().trimmed().isEmpty()}});
        }
        return {{"ok",true},{"dryRun",true},{"executed",0},{"total",total},{"rounds",rows.size()},
                {"stopOnFailure",plan["stopOnFailure"]},{"items",summary}};
    }
    auto env = plan["variables"].toObject();
    QJsonArray results;
    int failures = 0;
    qsizetype reportBytes = 0;
    bool stop = false;
    for (int round = 0; !stop && round < rows.size(); ++round) {
        for (int index = 0; !stop && index < items.size(); ++index) {
            auto request = items.at(index).toObject();
            request["variables"] = env;
            // 每一步单独等待。终止 CLI 或丢失连接后不会有后台队列继续写设备。
            const auto result = call(window, {{"cmd","http"},{"request",request},{"runScripts",true},
                                             {"collectionRow", rows.at(round)}}, httpScriptTimeout);
            const int status = result["status"].toInt();
            const bool completed = result["collectionDone"].toBool();
            const bool ok = completed && result["ok"].toBool() && status >= 200 && status < 400 &&
                            !result["truncated"].toBool();
            if (result["variables"].isObject()) env = result["variables"].toObject();
            QJsonArray assertions;
            int passed = 0, failed = 0;
            for (const auto &test : result["tests"].toArray()) {
                const auto obj = test.toObject();
                if (obj["type"] == "log") continue;
                assertions.append(obj);
                if (obj["type"] == "pass") ++passed;
                if (obj["type"] == "fail") ++failed;
            }
            QJsonObject step{{"round",round+1},{"index",index+1},{"name",request["name"]},
                             {"method",request["method"]},{"status",status},{"elapsedMs",result["elapsedMs"].toInt()},
                             {"outcome",ok ? "passed" : "failed"},{"passed",passed},{"failed",failed},
                             {"tests",assertions}};
            if (!ok) {
                ++failures;
                step["error"] = result["error"].toString().isEmpty() ?
                    QString("HTTP %1").arg(status) : result["error"].toString().left(512);
                stop = !completed || request["critical"].toBool() || plan["stopOnFailure"].toBool(true);
            }
            reportBytes += QJsonDocument(step).toJson(QJsonDocument::Compact).size();
            if (reportBytes > 16 * 1024 * 1024) {
                stop = true;
                if (ok) ++failures;
                step["error"] = "断言报告超过 16 MiB，后续请求已停止";
                step["outcome"] = "failed";
            }
            results.append(step);
        }
    }
    return {{"ok",failures == 0},{"total",total},{"executed",results.size()},{"failed",failures},
            {"passed",results.size()-failures},{"skipped",total-results.size()},{"stopped",stop},
            {"results",results}};
}
} // namespace WtCli
