#include "http_client.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringDecoder>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <utility>

namespace {
constexpr int maxUrl = 8192;
constexpr int maxHeaders = 128;
constexpr int maxHeaderBytes = 64 * 1024;
constexpr int maxUpload = 1024 * 1024;
constexpr int maxParts = 128;
constexpr int maxFile = 16 * 1024 * 1024;
constexpr int maxForm = 32 * 1024 * 1024;
constexpr int maxDownload = 8 * 1024 * 1024;
constexpr qint64 maxDiskBytes = 4LL * 1024 * 1024 * 1024;
constexpr int maxRedirects = 5;

struct Upload {
    QString name;
    QByteArray data;
};

struct Attachments {
    HttpClient::FileSource source;
    QMap<QString, Upload> files;
};

struct Request {
    QString id, method;
    QUrl url;
    QMap<QByteArray, QByteArray> headers;
    QByteArray body;
    QList<QHttpPart> parts;
    QByteArray boundary;
    int timeout = 15000;
    bool follow = true;
    bool hasBody() const { return !body.isEmpty() || !parts.isEmpty(); }
};

bool unsafeText(const QString &s) {
    static const QRegularExpression controls(R"([\x00-\x1f\x7f-\x9f\x{2028}\x{2029}])");
    return !s.isValidUtf16() || s.contains(controls);
}

bool validUrl(const QUrl &url) {
    static const QRegularExpression escapedControl("%(?:[01][0-9a-f]|7f)", QRegularExpression::CaseInsensitiveOption);
    const auto authority = url.authority(QUrl::FullyEncoded);
    return url.isValid() && (url.scheme() == "http" || url.scheme() == "https") &&
           !url.host().isEmpty() && !authority.contains('@') && !authority.endsWith(':') &&
           url.port() != 0 && url.toEncoded().size() <= maxUrl &&
           !url.toString(QUrl::FullyEncoded).contains(escapedControl);
}

bool sameOrigin(const QUrl &a, const QUrl &b) {
    const int port = a.scheme() == "https" ? 443 : 80;
    return a.scheme() == b.scheme() && a.host() == b.host() && a.port(port) == b.port(port);
}

bool validFileName(const QString &name) {
    return !name.trimmed().isEmpty() && name != "." && name != ".." && !unsafeText(name) &&
           !name.contains('/') && !name.contains('\\') && !name.contains(':') && name.toUtf8().size() <= 255;
}

QString filePart(const QJsonObject &part, const Attachments &attachments, Upload &file) {
    if (attachments.source == HttpClient::FileSource::NativePicker) {
        if (part.contains("dataBase64")) return "请通过本窗口的文件选择框添加附件";
        const auto it = attachments.files.constFind(part["fileId"].toString());
        if (it == attachments.files.cend()) return "附件未选择或已失效，请重新选择文件";
        file = it.value();
    } else {
        // 命令行只解码标准输入中的数据，无论请求内容如何都不打开本机文件。
        file.name = part["fileName"].toString();
        if (part.contains("fileId") || !validFileName(file.name) || !part["dataBase64"].isString())
            return "命令行附件需要纯文件名 fileName 和标准 Base64 数据 dataBase64";
        const auto encoded = part["dataBase64"].toString().toLatin1();
        if (encoded.size() > 512 * 1024) return "命令行附件超过输入大小限制";
        auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded || decoded.decoded.toBase64() != encoded) return "附件 Base64 数据格式错误";
        file.data = std::move(decoded.decoded);
    }
    return {};
}

QString parseParts(const QJsonArray &parts, const Attachments &attachments, Request &r) {
    if (parts.isEmpty() || parts.size() > maxParts) return "请添加 1 至 128 个表单字段";
    static const QRegularExpression mime(
        R"(\A[\w!#$%&'*+.^|~-]+/[\w!#$%&'*+.^|~-]+(?:; *charset=[\w.-]+)?\z)", QRegularExpression::CaseInsensitiveOption);
    qsizetype total = 0, textBytes = 0;
    for (const auto &value : parts) {
        const auto part = value.toObject();
        const auto key = part["key"].toString(), type = part["type"].toString();
        if (key.trimmed().isEmpty() || key.toUtf8().size() > 256 || unsafeText(key) ||
            key.contains('"') || key.contains('\\')) return "表单字段名格式无效或超过 256 字节";
        if (part.contains("path") || part.contains("filePath") || part.contains("src"))
            return "不允许通过路径指定上传文件";
        auto contentType = part["contentType"].toString();
        if ((part.contains("contentType") && !part["contentType"].isString()) ||
            (!contentType.isEmpty() && (contentType.size() > 256 || !mime.match(contentType).hasMatch())))
            return "表单字段 Content-Type 格式无效";
        QByteArray disposition = "form-data; name=\"" + key.toUtf8() + "\"";
        QByteArray bytes;
        if (type == "file") {
            Upload file;
            const auto error = filePart(part, attachments, file);
            if (!error.isEmpty()) return error;
            disposition += "; filename=\"" + file.name.toUtf8().replace("\"", "%22") + "\"";
            if (contentType.isEmpty()) contentType = "application/octet-stream";
            bytes = std::move(file.data);
        } else if (type == "text") {
            const auto text = part["value"].toString();
            if (!part["value"].isString() || !text.isValidUtf16() || text.contains(QChar::Null) || part.contains("fileId") ||
                part.contains("dataBase64")) return "表单文本字段格式无效";
            bytes = text.toUtf8();
            textBytes += bytes.size();
            if (textBytes > maxUpload) return "表单文本总计不能超过 1 MiB";
        } else {
            return "表单字段类型必须为 text 或 file";
        }
        total += bytes.size();
        if (total > maxForm) return "表单文件与文本总计不能超过 32 MiB";
        QHttpPart item;
        item.setRawHeader("Content-Disposition", disposition);
        if (!contentType.isEmpty()) item.setRawHeader("Content-Type", contentType.toLatin1());
        item.setBody(bytes);
        r.parts.append(item);
    }
    r.boundary = "WaveTrace-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    return {};
}

QString parseContent(const QJsonObject &obj, Request &r, const Attachments &attachments) {
    const auto list = obj.value("headers");
    if ((!list.isUndefined() && !list.isArray()) || list.toArray().size() > maxHeaders)
        return "请求头必须为数组，最多 128 项";
    static const QRegularExpression token(R"(\A[A-Za-z0-9!#$%&'*+.^_\x60|~-]+\z)");
    static const QList<QByteArray> reserved{
        "host", "content-length", "transfer-encoding", "connection", "keep-alive", "te", "trailer",
        "upgrade", "proxy-authorization", "proxy-authenticate", "proxy-connection", "expect"};
    qsizetype size = 0;
    for (const auto &item : list.toArray()) {
        const auto h = item.toObject();
        const auto key = h["key"].toString(), value = h["value"].toString();
        if (key.size() > 256 || !token.match(key).hasMatch() || !h["value"].isString() ||
            value.size() > maxHeaderBytes || unsafeText(value))
            return "请求头名称或值无效，请检查字段格式及控制字符";
        const auto name = key.toLatin1().toLower(), bytes = value.toUtf8();
        if (reserved.contains(name)) return "主机、消息长度或连接管理相关请求头由网络引擎管理";
        if (r.headers.contains(name)) return "请求头名称不能重复，不区分大小写";
        size += name.size() + bytes.size() + 4;
        if (size > maxHeaderBytes) return "请求头总大小不能超过 64 KiB";
        r.headers.insert(name, bytes);
    }

    if (obj.contains("auth") && !obj["auth"].isObject()) return "认证信息格式无效";
    const auto auth = obj["auth"].toObject();
    const auto type = auth.contains("type") ? auth["type"].toString() : QStringLiteral("none");
    if (type != "none") {
        if (r.headers.contains("authorization")) return "已设置 Authorization 请求头，请勿重复配置认证";
        QByteArray value;
        if (type == "basic") {
            const auto user = auth["username"].toString(), pass = auth["password"].toString();
            if (user.isEmpty() || user.size() + pass.size() > maxHeaderBytes || user.contains(':') ||
                (auth.contains("password") && !auth["password"].isString()) || unsafeText(user) || unsafeText(pass))
                return "Basic 认证需要有效用户名，用户名不能含冒号";
            value = "Basic " + (user + ':' + pass).toUtf8().toBase64();
        } else if (type == "bearer") {
            const auto secret = auth["token"].toString();
            if (secret.isEmpty() || secret.size() > maxHeaderBytes || unsafeText(secret) || secret.contains(' '))
                return "Bearer 认证需要有效令牌";
            value = "Bearer " + secret.toUtf8();
        } else {
            return "不支持此认证方式";
        }
        size += value.size() + 17;
        r.headers.insert("authorization", value);
    }

    const auto kind = obj.contains("bodyType") ? obj["bodyType"].toString() : QStringLiteral("none");
    if (kind != "none") {
        if (r.method == "GET" || r.method == "HEAD") return "GET 和 HEAD 请求不支持正文";
        const auto text = obj["body"].toString();
        if ((obj.contains("body") || kind != "multipart") && (!obj["body"].isString() || !text.isValidUtf16()))
            return "请求正文必须为有效文本";
        if (text.size() > maxUpload || (r.body = text.toUtf8()).size() > maxUpload)
            return "请求正文不能超过 1 MiB";
        QByteArray contentType;
        if (kind == "multipart") {
            if (!text.isEmpty()) return "文件表单请使用 parts，正文 body 应为空";
            const auto previous = r.headers.take("content-type");
            if (!previous.isEmpty()) {
                if (previous.split(';').first().trimmed().toLower() != "multipart/form-data")
                    return "文件表单的 Content-Type 应为 multipart/form-data";
                size -= previous.size() + 16;
            }
            const auto error = parseParts(obj["parts"].toArray(), attachments, r);
            if (!error.isEmpty()) return error;
            contentType = "multipart/form-data; boundary=" + r.boundary;
        } else if (kind == "json") {
            // Qt 6.5 的 QJsonDocument 只直接读取对象或数组，外包数组也能校验单个 JSON 标量。
            if (QJsonDocument::fromJson("[" + r.body + "]").array().size() != 1)
                return "请检查 JSON 正文格式";
            contentType = "application/json";
        } else if (kind == "form") {
            contentType = "application/x-www-form-urlencoded";
        } else if (kind == "text") {
            contentType = "text/plain; charset=utf-8";
        } else {
            return "不支持此请求正文格式";
        }
        if (!r.headers.contains("content-type")) {
            size += contentType.size() + 16;
            r.headers.insert("content-type", contentType);
        }
    }
    if (size > maxHeaderBytes || r.headers.size() > maxHeaders)
        return "含认证的请求头不能超过 128 项或 64 KiB";
    return {};
}

QString parseRequest(const QJsonObject &obj, Request &r, const Attachments &attachments) {
    static const QRegularExpression id(R"(\A[A-Za-z0-9_.:-]{1,64}\z)");
    static const QStringList methods{"GET", "POST", "PUT", "PATCH", "DELETE", "OPTIONS", "HEAD"};
    const auto name = obj["id"].toString();
    if (!id.match(name).hasMatch()) return "请求 ID 无效";
    r.id = name;
    if (obj["action"] != "send") return "未知 HTTP 操作";
    const auto method = obj["method"].toString();
    if (!methods.contains(method)) return "不支持此 HTTP 方法";
    r.method = method;
    const auto url = obj["url"].toString();
    if (url.size() > maxUrl || url.toUtf8().size() > maxUrl || unsafeText(url))
        return "地址不能超过 8192 字节或包含控制字符";
    const QUrl parsed(url, QUrl::StrictMode);
    if (!validUrl(parsed))
        return "请输入有效的 HTTP 或 HTTPS 地址，地址不能包含用户名、密码或控制字符";
    r.url = parsed.adjusted(QUrl::RemoveFragment);
    if (obj.contains("timeoutMs")) r.timeout = obj["timeoutMs"].toInt();
    if (r.timeout < 100 || r.timeout > 120000) return "超时必须为 100 至 120000 毫秒之间的整数";
    if (obj.contains("followRedirects") && !obj["followRedirects"].isBool())
        return "自动跳转选项必须是布尔值";
    r.follow = obj["followRedirects"].toBool(true);
    return parseContent(obj, r, attachments);
}

QJsonObject envelope(const Request &r, const QString &action, const QString &error = {}) {
    return {{"type", "http"}, {"action", action}, {"id", r.id}, {"method", r.method},
            {"url", r.url.toString(QUrl::FullyEncoded)}, {"status", 0}, {"reason", ""},
            {"headers", QJsonArray{}}, {"body", ""}, {"base64", false}, {"bytes", 0},
            {"elapsedMs", 0}, {"error", error}, {"truncated", false}};
}

QString networkError(QNetworkReply *reply, int code) {
    // Qt 也把完整的 4xx、5xx 响应映射为错误。只忽略状态码本身引起的错误，
    // 否则收到响应头之后发生的断连、超时等会被误判为完整响应。
    const auto error = reply->error();
    if (code >= 400 && code <= 599) {
        switch (error) {
        case QNetworkReply::ProtocolInvalidOperationError:
        case QNetworkReply::AuthenticationRequiredError:
        case QNetworkReply::ContentAccessDenied:
        case QNetworkReply::ContentNotFoundError:
        case QNetworkReply::ContentOperationNotPermittedError:
        case QNetworkReply::ProxyAuthenticationRequiredError:
        case QNetworkReply::ContentConflictError:
        case QNetworkReply::ContentGoneError:
        case QNetworkReply::UnknownContentError:
        case QNetworkReply::InternalServerError:
        case QNetworkReply::OperationNotImplementedError:
        case QNetworkReply::ServiceUnavailableError:
        case QNetworkReply::UnknownServerError: return {};
        default: break;
        }
    }
    // 不回传可能带查询参数的 errorString()。
    switch (error) {
    case QNetworkReply::NoError: return code ? QString{} : QStringLiteral("未收到有效的 HTTP 响应");
    case QNetworkReply::HostNotFoundError: return "无法解析主机名";
    case QNetworkReply::ConnectionRefusedError: return "目标拒绝连接";
    case QNetworkReply::RemoteHostClosedError: return "对端提前关闭连接";
    case QNetworkReply::TimeoutError: return "请求超时";
    case QNetworkReply::SslHandshakeFailedError: return "TLS 握手或证书校验失败";
    default: return QString("网络请求失败（错误码 %1）").arg(int(error));
    }
}

bool binaryBody(const QByteArray &body, const QByteArray &type) {
    if (body.isEmpty()) return false;
    if (type == "application/octet-stream" || !body.isValidUtf8()) return true;
    for (const unsigned char c : body)
        if (c < 32 && c != '\r' && c != '\n' && c != '\t') return true;
    return false;
}
} // namespace

struct HttpClient::Impl {
    Impl(HttpClient *owner, FileSource source) : owner(owner), attachments{source, {}} {
        manager.setProxy(QNetworkProxy::NoProxy);
        deadline.setSingleShot(true);
        deadline.setTimerType(Qt::PreciseTimer);
        QObject::connect(&deadline, &QTimer::timeout, owner, [this] { finish("请求超时"); });
    }
    ~Impl() { release(); }

    HttpClient *owner;
    Attachments attachments;
    QNetworkAccessManager manager;
    QNetworkReply *reply = nullptr;
    QTimer deadline;
    QElapsedTimer clock;
    Request current;
    QByteArray verb, data;
    int redirects = 0;
    QJsonObject last;
    QString lastFinishedId;
    std::unique_ptr<QSaveFile> output;
    qint64 written = 0, lastProgress = 0;

    void release() {
        if (!reply) return;
        auto *old = std::exchange(reply, nullptr);
        old->disconnect(owner);
        if (!old->isFinished()) old->abort();
        old->deleteLater();
    }

    int code() const {
        return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    }

    void startHop() {
        QNetworkRequest request(current.url);
        if (output) request.setTransferTimeout(current.timeout);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
        for (auto it = current.headers.cbegin(); it != current.headers.cend(); ++it)
            request.setRawHeader(it.key(), it.value());
        if (verb == "HEAD") reply = manager.head(request);
        else if (verb == "GET") reply = manager.get(request);
        else if (!current.parts.isEmpty()) {
            // 重定向时用原快照新建可从头读取的表单，不重读磁盘，也不复用旧回复的设备。
            auto *form = new QHttpMultiPart(QHttpMultiPart::FormDataType);
            form->setBoundary(current.boundary);
            for (const auto &item : std::as_const(current.parts)) form->append(item);
            reply = manager.sendCustomRequest(request, verb, form);
            form->setParent(reply);
        }
        // POST 不传上传设备时 Qt 会将查询参数移入正文。即使正文为空也传入显式数据。
        else if (current.body.isEmpty() && verb != "POST") reply = manager.sendCustomRequest(request, verb);
        else reply = manager.sendCustomRequest(request, verb, current.body);
        reply->setReadBufferSize(64 * 1024);
        QObject::connect(reply, &QNetworkReply::readyRead, owner, [this] { drain(); });
        QObject::connect(reply, &QNetworkReply::finished, owner, [this] { completed(); });
        if (reply->isFinished())
            QTimer::singleShot(0, reply, [this, hop = reply] { if (reply == hop) completed(); });
    }

    bool drain() {
        if (!reply || !reply->isOpen()) return false;
        if (output && code() >= 200 && code() < 300) {
            const auto total = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
            while (reply->bytesAvailable()) {
                const auto chunk = reply->read(64 * 1024);
                if (chunk.isEmpty()) break;
                if (total > maxDiskBytes || written + chunk.size() > maxDiskBytes) {
                    finish("下载超过 4 GiB 上限");
                    return true;
                }
                if (output->write(chunk) != chunk.size()) {
                    finish("写入失败，请检查磁盘空间和权限");
                    return true;
                }
                written += chunk.size();
            }
            if (clock.elapsed() - lastProgress >= 150) {
                lastProgress = clock.elapsed();
                emit owner->message({{"type","http"},{"action","progress"},{"id",current.id},
                                     {"bytes",written},{"total",total}});
            }
            return false;
        }
        if (output && code() >= 300 && code() < 400 && current.follow && reply->hasRawHeader("Location")) {
            reply->readAll();
            return false;
        }
        data += reply->read(maxDownload + 1 - data.size());
        if (data.size() > maxDownload) {
            // 留出一个预读字节，避免在 UTF-8 字符中间截断导致整段文字被当作二进制。
            int end = maxDownload;
            while (end > maxDownload - 3 && (data.at(end) & 0xc0) == 0x80) --end;
            if (end != maxDownload) {
                const auto lead = static_cast<unsigned char>(data.at(end));
                const int length = lead < 0xc2 || lead > 0xf4 ? 0 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
                const auto type = reply->rawHeader("Content-Type").split(';').value(0).trimmed().toLower();
                if (end + length <= maxDownload || (!type.startsWith("text/") && !type.endsWith("json") &&
                    !type.endsWith("xml")) || !QByteArrayView(data).first(end).isValidUtf8())
                    end = maxDownload;
            }
            data.truncate(end);
            finish({}, true);
            return true;
        }
        return false;
    }

    void completed() {
        if (!reply || drain()) return;
        const int status = code();
        const auto failure = networkError(reply, status);
        if (!failure.isEmpty()) return finish(failure);
        const auto location = reply->rawHeader("Location");
        if (!current.follow || location.isEmpty() ||
            (status != 301 && status != 302 && status != 303 && status != 307 && status != 308))
            return finish();
        if (++redirects > maxRedirects) return finish("自动跳转超过 5 次");
        if (location.size() > maxUrl || unsafeText(QString::fromUtf8(location)))
            return finish("跳转地址过长或含控制字符");
        const auto target = QUrl::fromEncoded(location, QUrl::StrictMode);
        const auto next = current.url.resolved(target);
        if (!target.isValid() || !validUrl(next))
            return finish("跳转地址无效或包含不允许的认证信息");
        if (current.url.scheme() == "https" && next.scheme() != "https")
            return finish("已阻止 HTTPS 降级跳转");
        if ((status == 303 && verb != "HEAD") || ((status == 301 || status == 302) && verb == "POST")) {
            verb = "GET";
            current.body.clear();
            current.parts.clear();
            current.headers.remove("content-type");
            current.headers.remove("content-encoding");
        }
        if (!sameOrigin(current.url, next)) {
            if (current.hasBody()) return finish("已阻止跨站跳转重发请求正文");
            // 跨源后即使跳回原站也不恢复用户请求头。
            current.headers.clear();
        }
        release();
        data.clear();
        current.url = next.adjusted(QUrl::RemoveFragment);
        startHop();
    }

    void finish(const QString &error = {}, bool truncated = false) {
        if (!reply) return;
        deadline.stop();
        auto response = envelope(current, "response", error);
        response["elapsedMs"] = clock.elapsed();
        response["status"] = code();
        response["reason"] = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString().left(1024);
        QJsonArray fields;
        qsizetype bytes = 0;
        for (const auto &pair : reply->rawHeaderPairs()) {
            bytes += pair.first.size() + pair.second.size() + 4;
            if (fields.size() >= maxHeaders || bytes > maxHeaderBytes) {
                truncated = true;
                break;
            }
            fields.append(QJsonObject{{"key", QString::fromLatin1(pair.first)},
                                      {"value", QString::fromLatin1(pair.second)}});
        }
        response["headers"] = fields;
        response["truncated"] = truncated;
        response["bytes"] = qint64(data.size());
        if (output) {
            if (code() >= 200 && code() < 300) {
                response["bytes"] = written;
                // 下载不会用无正文的成功响应覆盖已选择的固件。QSaveFile 未提交时保留原文件。
                if (error.isEmpty() && (code() == 204 || code() == 205 || !written)) {
                    response["error"] = "响应没有内容，未保存文件";
                } else if (error.isEmpty() && !truncated) {
                    if (output->commit()) response["downloaded"] = true;
                    else response["error"] = "保存失败，请检查磁盘空间和权限";
                } else if (error.isEmpty()) response["error"] = "响应头过大，未保存文件";
            } else if (error.isEmpty()) response["error"] = "未收到成功响应，未保存文件";
            output.reset();
        }
        const auto type = reply->rawHeader("Content-Type").split(';').value(0).trimmed().toLower();
        const bool binary = binaryBody(data, type);
        response["base64"] = binary;
        QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom);
        response["body"] = binary ? QString::fromLatin1(data.toBase64()) : QString(utf8(data));
        release();
        lastFinishedId = current.id;
        current = {};
        data = {};
        last = response;
        emit owner->message(response);
    }

    void handle(const QJsonObject &obj, const QString &path = {}) {
        if (obj["action"] == "cancel") {
            const auto id = obj["id"].toString();
            if (reply && current.id == id) return finish("请求已取消");
            // 忽略完成事件之后才到达的取消，不能为同一请求生成第二份结果。
            if (lastFinishedId == id && !id.isEmpty()) return;
        }
        Request input;
        const auto error = parseRequest(obj, input, attachments);
        if (reply || !error.isEmpty()) {
            const auto reason = obj["action"] == "cancel" ? "没有匹配的 HTTP 请求" :
                                reply ? "已有 HTTP 请求正在执行" : error;
            auto failure = envelope(input, "response", reason);
            if (!reply && obj["action"] == "send") {
                last = failure;
                lastFinishedId = input.id;
            }
            emit owner->message(failure);
            return;
        }
        if (!path.isEmpty()) {
            if (input.method == "HEAD")
                return emit owner->message(envelope(input, "response", "HEAD 请求没有正文"));
            output = std::make_unique<QSaveFile>(path);
            if (!output->open(QIODevice::WriteOnly)) {
                output.reset();
                return emit owner->message(envelope(input, "response", "无法创建下载文件"));
            }
            written = lastProgress = 0;
        }
        current = std::move(input);
        verb = current.method.toLatin1();
        redirects = 0;
        last = {};
        clock.start();
        deadline.setTimerType(output ? Qt::CoarseTimer : Qt::PreciseTimer);
        deadline.start(output ? 30 * 60 * 1000 : current.timeout);
        startHop();
        emit owner->message(envelope(current, "started"));
    }
};

HttpClient::HttpClient(QObject *parent, FileSource source) : QObject(parent), d(std::make_unique<Impl>(this, source)) {}
HttpClient::~HttpClient() = default;

QJsonObject HttpClient::selectFile(const QString &path, const QString &replaceId) {
    if (d->attachments.source != FileSource::NativePicker) return {{"error", "当前会话不支持文件选择"}};
    if (path.isEmpty()) return {};
    auto &files = d->attachments.files;
    if (files.size() >= maxParts && !files.contains(replaceId)) return {{"error", "最多选择 128 个附件"}};
    const QFileInfo info(path);
    if (!info.isFile() || !validFileName(info.fileName())) return {{"error", "请选择有效文件"}};
    const auto size = info.size();
    if (size < 0 || size > maxFile) return {{"error", "单个附件不能超过 16 MiB"}};
    qint64 total = size;
    for (auto it = files.cbegin(); it != files.cend(); ++it)
        if (it.key() != replaceId) total += it->data.size();
    if (total > maxForm) return {{"error", "已选择的附件总计不能超过 32 MiB"}};

    // 选择时读取有界快照。重发、替换和删除均不再访问路径指向的文件。
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {{"error", "无法打开附件，请检查读取权限"}};
    const auto bytes = file.read(size + 1);
    if (bytes.size() != size || file.error() != QFileDevice::NoError)
        return {{"error", "附件读取失败或已变化，请重新选择"}};
    const auto id = QUuid::createUuid().toString(QUuid::Id128);
    files.remove(replaceId);
    files.insert(id, Upload{info.fileName(), bytes});
    return {{"fileId", id}, {"fileName", info.fileName()}, {"bytes", size}};
}

void HttpClient::releaseFile(const QString &id) { d->attachments.files.remove(id); }
void HttpClient::releaseFiles() { d->attachments.files.clear(); }

// 复用实际发送时的校验规则。带占位符的地址和 JSON 已在前端检查模板，
// 其最终值可能由上一步脚本生成，在实际发送前还会完整校验一次。
QString HttpClient::validateCollectionItem(QJsonObject item) {
    for (const auto key : {"parts", "headers"}) {
        QJsonArray enabled;
        for (const auto &entry : item.value(key).toArray())
            if (entry.toObject().value("enabled").toBool(true))
                enabled.append(entry);
        item[key] = enabled;
    }
    if (item["url"].toString().contains("{{"))
        item["url"] = "http://localhost/";
    if (item["bodyType"] == "json" && item["body"].toString().contains("{{"))
        item["body"] = "null";
    auto auth = item["auth"].toObject();
    static const QRegularExpression placeholder(R"(\{\{[^{}\r\n]{1,128}\}\})");
    for (auto key : {"username", "token"})
        if (auth[key].isString())
            auth[key] = auth[key].toString().replace(placeholder, "x");
    item["auth"] = auth;
    item["id"] = "preflight";
    item["action"] = "send";
    Request parsed;
    return parseRequest(item, parsed, {FileSource::InlineData, {}});
}

void HttpClient::handle(const QJsonObject &request) { d->handle(request); }
void HttpClient::download(const QJsonObject &request, const QString &pickedPath) {
    if (!pickedPath.isEmpty()) d->handle(request, pickedPath);
}
QJsonObject HttpClient::lastResponse() const { return d->last; }

QJsonObject HttpClient::status() const {
    const bool busy = d->reply != nullptr;
    return {{"busy", busy}, {"method", busy ? d->current.method : d->last.value("method").toString()},
            {"id", busy ? d->current.id : d->last.value("id").toString()},
            {"status", busy ? d->code() : d->last.value("status").toInt()},
            {"bytes", busy ? (d->output ? d->written : qint64(d->data.size())) : d->last.value("bytes").toInteger()},
            {"elapsedMs", busy ? d->clock.elapsed() : d->last.value("elapsedMs").toInteger()}};
}
