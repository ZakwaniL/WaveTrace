#include "updater.h"
#include "installer.h"
#include "release.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QThread>
#include <QVersionNumber>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace WaveUpdate {
namespace {
const QString api = QStringLiteral("https://api.github.com/repos/ZakwaniL/WaveTrace/releases/");
const QString releases = QStringLiteral("https://github.com/ZakwaniL/WaveTrace/releases/");
constexpr qint64 maxMetadata = 1024 * 1024;
constexpr qint64 maxPackage = 256 * 1024 * 1024;

// 锁贯穿磁盘校验和解包过程，避免验证的是一个文件，安装时又读到另一个文件。
#ifdef Q_OS_WIN
struct ReadLock {
    HANDLE handle;
    explicit ReadLock(const QString &path)
        : handle(CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), GENERIC_READ,
                             FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
    ~ReadLock() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
    }
};
#endif
} // namespace

Updater::Updater(QObject *parent) : QObject(parent) {
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [this] { fail("更新请求超时，请检查网络后重试。"); });
}

Updater::~Updater() {
    stopTransfer();
    // 安装线程不等待 UI。最后一个窗口关闭时也要等它完成落盘或清理，再销毁子对象。
    if (installerThread)
        installerThread->wait();
}

QJsonObject Updater::state() const {
    return {{"phase", phase},
            {"current", WaveTraceRelease::version},
            {"latest", release.version},
            {"message", message},
            {"progress", progress},
            {"size", release.size},
            {"automatic", automatic}};
}

void Updater::setPhase(const QString &name, const QString &text) {
    phase = name;
    message = text;
    emit changed();
}

// 版本、下载地址和包名必须指向同一条正式发布记录，不使用发布说明中的链接。
QString Updater::parseRelease(const QJsonObject &json, Release &result) {
    result = {};
    const auto tag = json["tag_name"].toString();
    static const QRegularExpression versionPattern(
        R"(\Av(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\z)");
    if (json["draft"].toBool(true) || json["prerelease"].toBool(true) ||
        !versionPattern.match(tag).hasMatch())
        return "未找到有效的正式版本。";
    const auto id = json["id"].toInteger();
    if (id <= 0 || json["url"] != api + QString::number(id) || json["html_url"] != releases + "tag/" + tag)
        return "发布信息与 WaveTrace 仓库不匹配。";
    const auto version = tag.mid(1);
    if (QVersionNumber::fromString(version) <= QVersionNumber::fromString(WaveTraceRelease::version)) {
        result.version = version;
        return {};
    }

    const auto name = "WaveTrace-" + tag + "-windows-x64.zip";
    const auto url = releases + "download/" + tag + "/" + name;
    QJsonObject asset;
    for (const auto &item : json["assets"].toArray()) {
        const auto obj = item.toObject();
        if (obj["name"] != name)
            continue;
        if (!asset.isEmpty())
            return "发现重复的更新包，已停止下载。";
        asset = obj;
    }
    const auto size = asset["size"].toInteger();
    const auto digest = asset["digest"].toString();
    static const QRegularExpression digestPattern(R"(\Asha256:[0-9a-fA-F]{64}\z)");
    if (asset["state"] != "uploaded" || asset["browser_download_url"] != url)
        return "未找到对应的 Windows x64 正式更新包。";
    if (size <= 0 || size > maxPackage || !digestPattern.match(digest).hasMatch())
        return "更新包缺少有效的大小或 SHA-256 校验信息。";
    result = {version, QUrl(url), QByteArray::fromHex(digest.mid(7).toLatin1()), size};
    return {};
}

bool Updater::allowedRedirect(const QUrl &url) {
    return url.isValid() && url.scheme() == "https" && url.port(443) == 443 &&
           !url.authority().contains('@') && !url.hasFragment() &&
           (url.host() == "release-assets.githubusercontent.com" ||
            url.host() == "objects.githubusercontent.com");
}

void Updater::check(bool automaticCheck) {
    if (active || phase == "installing")
        return;
    automatic = automaticCheck;
    release = {};
    executable.clear();
    progress = redirects = 0;
    deadline.start(20000);
    request(QUrl(api + "latest"));
    setPhase("checking", "正在检查正式版本…");
}

void Updater::download(const QString &parentDir) {
    if (phase != "available" || active || parentDir.isEmpty())
        return;
    automatic = false;
    if (!QDir::isAbsolutePath(parentDir) || !QDir(parentDir).exists())
        return fail("请选择有效的安装目录。");
    staging = std::make_shared<QTemporaryDir>(QDir::temp().filePath("WaveTrace-update-XXXXXX"));
    if (!staging->isValid())
        return fail("无法创建临时目录。");
    destination = parentDir;
    archive.setFileName(staging->filePath("package.zip"));
    if (!archive.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return fail("无法创建临时更新包。");
    progress = redirects = 0;
    deadline.start(10 * 60 * 1000);
    request(release.url);
    setPhase("downloading", "正在下载更新包…");
}

void Updater::request(const QUrl &url) {
    if (!network)
        network = new QNetworkAccessManager(this);
    received = 0;
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", QByteArray("WaveTrace/") + WaveTraceRelease::version);
    req.setRawHeader("Accept-Encoding", "identity");
    req.setRawHeader("Accept", staging ? "application/octet-stream" : "application/vnd.github+json");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(20000);
    auto *reply = active = network->get(req);
    reply->setReadBufferSize(128 * 1024);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { read(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finish(reply); });
}

void Updater::read(QNetworkReply *reply) {
    if (reply != active)
        return;
    const bool ok = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
    const qint64 limit = !ok ? 64 * 1024 : staging ? release.size : maxMetadata;
    while (reply->bytesAvailable()) {
        const auto bytes = reply->read(64 * 1024);
        if (bytes.isEmpty() || (received += bytes.size()) > limit)
            return fail("服务器返回的数据大小异常，已停止更新。");
        if (!ok)
            continue;
        if (!staging)
            metadata += bytes;
        else if (archive.write(bytes) != bytes.size())
            return fail("更新包写入失败，请检查磁盘空间。");
    }
    if (ok && staging) {
        const int percent = int(received * 100 / release.size);
        if (progress != percent) {
            progress = percent;
            emit changed();
        }
    }
}

void Updater::finish(QNetworkReply *reply) {
    read(reply);
    if (active != reply)
        return;
    active = nullptr;
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError)
        return fail(status == 403 || status == 429 ? "GitHub 暂时限制了访问，请稍后重试。"
                                                   : "无法获取更新，请检查网络连接或稍后重试。");
    if (staging && (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)) {
        const auto next = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (++redirects > 3 || !allowedRedirect(next))
            return fail("已阻止不受信任的更新包重定向。");
        return request(next);
    }
    deadline.stop();
    if (status != 200)
        return fail("更新服务器响应异常。");
    if (!staging) {
        const auto error = parseRelease(QJsonDocument::fromJson(metadata).object(), release);
        metadata.clear();
        if (!error.isEmpty())
            return fail(error);
        if (release.url.isEmpty())
            return setPhase("current", "当前没有可用更新。");
        return setPhase("available", "发现新版本 " + release.version);
    }
    if (received != release.size || !archive.flush())
        return fail("下载不完整，请重新检查更新。");
    archive.close();
    installVerified();
}

void Updater::stopTransfer() {
    deadline.stop();
    if (active) {
        auto *reply = active;
        active = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    metadata.clear();
    archive.close();
    staging.reset();
}

void Updater::fail(const QString &reason) {
    stopTransfer();
    progress = 0;
    setPhase("error", reason);
}

void Updater::cancel() {
    if (!active)
        return;
    const bool downloading = bool(staging);
    stopTransfer();
    progress = 0;
    setPhase(downloading ? "available" : "idle", downloading ? "已取消下载。" : "已取消检查。");
}

bool Updater::verified(QFile &file, const Release &release) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && file.size() == release.size && hash.addData(&file) &&
           file.error() == QFile::NoError && file.pos() == release.size && hash.result() == release.sha256;
}

void Updater::installVerified() {
    struct Result {
        QString exe, error;
    };
    auto result = std::make_shared<Result>();
    // 工作线程独立持有临时目录。即使窗口关闭，归档也要等安装器结束读取后才能清理。
    auto *worker = QThread::create([dir = std::move(staging), info = release, parent = destination, result] {
        const auto path = dir->filePath("package.zip");
#ifdef Q_OS_WIN
        ReadLock lock(path);
        if (lock.handle == INVALID_HANDLE_VALUE) {
            result->error = "无法锁定更新包，已停止安装。";
            return;
        }
#endif
        QFile file(path);
        if (!verified(file, info)) {
            result->error = "更新包大小或 SHA-256 校验失败，已停止安装。";
            return;
        }
        if (!install(path, info.version, parent, &result->exe, &result->error) || result->exe.isEmpty()) {
            result->exe.clear();
            if (result->error.isEmpty())
                result->error = "安装更新失败。";
        }
    });
    installerThread = worker;
    worker->setParent(this);
    connect(worker, &QThread::finished, this, [this, worker, result] {
        installerThread = nullptr;
        worker->deleteLater();
        if (result->exe.isEmpty())
            return fail(result->error);
        executable = result->exe;
        setPhase("installed", "新版本已安装。");
    });
    worker->start();
    setPhase("installing", "正在校验并安装更新…");
}
} // namespace WaveUpdate
