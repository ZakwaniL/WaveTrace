#include "session_bridge.h"
#include "app/window.h"
#include "transport/http_client.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>

namespace {
constexpr int maxCollectionBytes = 384 * 1024;
constexpr int maxImportBytes = 2 * 1024 * 1024;

QString revision(const QByteArray &data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

// 收藏只保存表单定义。即使在同一窗口重新载入，也必须重新选择附件。
QJsonArray collection(QJsonArray items) {
    for (auto entry : items) {
        auto item = entry.toObject();
        if (!item.contains("parts")) continue;
        auto parts = item["parts"].toArray();
        for (auto field : parts) {
            const auto part = field.toObject();
            QJsonObject clean;
            for (auto key : {"type", "key", "enabled", "contentType"}) clean.insert(key, part[key]);
            clean["value"] = part["type"] == "text" ? part["value"].toString() : QStringLiteral("");
            field = clean;
        }
        item["parts"] = parts;
        entry = item;
    }
    return items;
}

QString saveAs(QWidget *owner, const QString &name, const QByteArray &bytes) {
    const auto path = QFileDialog::getSaveFileName(owner, "另存为", name, "所有文件 (*)");
    if (path.isEmpty())
        return {};
    QSaveFile target(path);
    if (!target.open(QIODevice::WriteOnly) || target.write(bytes) != bytes.size() || !target.commit())
        return "保存失败，请检查写入权限和可用空间";
    return "文件已保存";
}
} // namespace

void SessionBridge::httpAction(const QJsonObject &request) {
    const auto op = request["action"].toString();
    if (op == "releaseFile" || op == "releaseFiles") {
        if (!httpClient) return;
        if (op == "releaseFiles") return httpClient->releaseFiles();
        return httpClient->releaseFile(request["fileId"].toString());
    }
    if (!httpClient && (op == "send" || op == "cancel" || op == "chooseFile")) {
        httpClient = new HttpClient(this, HttpClient::FileSource::NativePicker);
        connect(httpClient, &HttpClient::message, this, &SessionBridge::message);
    }
    if (op == "send" && request["download"].toBool()) {
        const auto path = QFileDialog::getSaveFileName(owner, "下载响应到文件", "response.bin", "所有文件 (*)");
        if (path.isEmpty())
            return emit message({{"type","http"},{"action","response"},{"id",request["id"]},{"error","已取消下载"}});
        return httpClient->download(request, path);
    }
    if (op == "send" || op == "cancel") return httpClient->handle(request);
    QJsonObject result{{"type", "http"}, {"action", op}};
    if (op == "chooseFile") {
        const auto row = request["row"].toString();
        result["row"] = row;
        if (row.isEmpty() || row.size() > 128) {
            result["error"] = "请选择有效的附件行";
        } else {
            const auto path = QFileDialog::getOpenFileName(owner, "选择上传文件", {}, "所有文件 (*)");
            const auto selected = httpClient->selectFile(path, request["fileId"].toString());
            for (auto it = selected.begin(); it != selected.end(); ++it) result.insert(it.key(), it.value());
        }
    } else if (op == "load" || op == "store") {
        // 只有主动保存的集合写入本地。历史、变量和响应不进入设置或操作日志。
        QSettings settings;
        const auto key = QStringLiteral("http/collection");
        const bool temporary = owner->temporary || qApp->property("cliSession").toBool();
        auto data = temporary ? property("httpCollection").toByteArray() : settings.value(key).toByteArray();
        if (op == "store") {
            const auto items = collection(request["items"].toArray());
            const auto bytes = QJsonDocument(items).toJson(QJsonDocument::Compact);
            if (request["revision"].toString() != revision(data)) {
                result["error"] = "其他窗口已修改收藏，已重新载入，请重试";
            } else if (!request["items"].isArray() || items.size() > 80 || bytes.size() > maxCollectionBytes) {
                result["error"] = "收藏最多 80 条，合计不超过 384 KB";
            } else if (temporary) {
                setProperty("httpCollection", bytes);
                data = bytes;
            } else {
                settings.setValue(key, bytes);
                settings.sync();
                if (settings.status() == QSettings::NoError)
                    data = bytes;
                else
                    result["error"] = "无法保存本地集合";
            }
        }
        result["items"] = collection(QJsonDocument::fromJson(data).array());
        result["revision"] = revision(data);
        result["temporary"] = temporary;
    } else if (op == "import") {
        const auto path = QFileDialog::getOpenFileName(owner, "导入 Postman 集合", {}, "Postman Collection (*.json)");
        if (!path.isEmpty()) {
            QFile file(path);
            if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
                result["error"] = "无法读取集合文件";
            else {
                auto data = file.read(maxImportBytes + 1);
                if (data.size() > maxImportBytes || file.error() != QFileDevice::NoError)
                    result["error"] = "集合读取失败或超过 2 MB";
                else
                    result["text"] = QString::fromUtf8(data);
            }
        }
    } else if (op == "export" || op == "exportReport") {
        const auto bytes = request["text"].toString().toUtf8();
        if (!QJsonDocument::fromJson(bytes).isObject())
            return notice("导出内容不是有效的 JSON 对象");
        const auto status = saveAs(owner, op == "exportReport" ? "WaveTrace-http-report.json" :
                                   "WaveTrace.postman_collection.json", bytes);
        if (!status.isEmpty())
            notice(status, status != "文件已保存");
        return;
    } else if (op == "copy") {
        const auto value = request["text"].toString();
        if (!value.isEmpty()) {
            QGuiApplication::clipboard()->setText(value);
            notice("已复制到剪贴板", false);
        }
        return;
    } else if (op == "saveResponse" || op == "copyResponse") {
        if (!httpClient)
            return;
        const auto response = httpClient->lastResponse();
        if (response.isEmpty() || response["id"] != request["id"])
            return notice("响应已变化，请重新发送请求");
        const auto body = response["body"].toString();
        const bool binary = response["base64"].toBool();
        if (op == "copyResponse") {
            QGuiApplication::clipboard()->setText(body);
            return notice(binary ? "已复制 Base64" : "已复制原始响应", false);
        }
        if (response["truncated"].toBool() || !response["error"].toString().isEmpty())
            return notice("响应不完整，请使用下载按钮重新发起请求");
        const auto status = saveAs(owner, binary ? "response.bin" : "response.txt",
                                   binary ? QByteArray::fromBase64(body.toLatin1()) : body.toUtf8());
        if (!status.isEmpty())
            notice(status, status != "文件已保存");
        return;
    } else {
        return;
    }
    emit message(result);
}
