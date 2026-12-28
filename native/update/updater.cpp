#include "updater.h"
#include "release.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QVersionNumber>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace WaveUpdate {
namespace {
const QString api = QStringLiteral("https://api.github.com/repos/ZakwaniL/WaveTrace/releases/");
const QString releases = QStringLiteral("https://github.com/ZakwaniL/WaveTrace/releases/");
const QRegularExpression versionPattern(
    R"(\Av(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\z)");
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
const QString packageSuffix = QStringLiteral("-macos-arm64.dmg");
#elif defined(Q_OS_MACOS)
const QString packageSuffix = QStringLiteral("-macos-x86_64.dmg");
#else
const QString packageSuffix = QStringLiteral("-windows-x64-Setup.exe");
#endif
constexpr qint64 maxMetadata = 1024 * 1024;
constexpr qint64 maxPackage = 256 * 1024 * 1024;

// 锁贯穿最后一次校验和创建进程，禁止在启动前写入、替换或删除安装包。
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

    const auto name = "WaveTrace-" + tag + packageSuffix;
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
        return "未找到适用于当前系统的正式更新包。";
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
    if (active)
        return;
    automatic = automaticCheck;
    release = {};
    executable.clear();
    progress = redirects = 0;
    deadline.start(20000);
    // 通常只需核对官方发布页的跳转目标，不消耗匿名 API 配额。
    request(QUrl(releases + "latest"));
    setPhase("checking", "正在检查正式版本…");
}

void Updater::download(const QString &parentDir) {
    if (phase != "available" || active || parentDir.isEmpty())
        return;
    automatic = false;
    const QDir folder(parentDir);
    if (!folder.isAbsolute() || !folder.exists())
        return setPhase("available", "请选择有效的下载目录。");
    const auto canonical = folder.canonicalPath();
    if (canonical.isEmpty())
        return setPhase("available", "无法访问下载目录，请重新选择。");
    const QDir target(canonical);
    destination = target.filePath(release.url.fileName());
    const QFileInfo existing(destination);
    if (existing.exists() || existing.isSymLink()) {
        QFile file(destination);
        if (!existing.isSymLink() && existing.isFile() && verified(file, release))
            return markReady();
        return setPhase("available", "此目录已有同名文件，未覆盖。请另选下载目录。");
    }
    // 临时文件与目标文件在同一卷，校验通过后才以正式文件名保存。
    staging = std::make_unique<QTemporaryDir>(target.filePath(".WaveTrace-XXXXXX"));
    if (!staging->isValid())
        return fail("无法创建临时目录，请检查下载目录的写入权限。");
    partial.setFileName(staging->filePath("setup.part"));
    if (!partial.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return fail("无法创建临时下载文件。");
    progress = redirects = 0;
    deadline.start(10 * 60 * 1000);
    request(release.url);
    setPhase("downloading", "正在下载安装包…");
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
    const bool probe = !staging && url == QUrl(releases + "latest");
    if (probe) {
        req.setRawHeader("Accept", "text/html");
        req.setTransferTimeout(6500);
    }
    auto *reply = active = probe ? network->head(req) : network->get(req);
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
        else if (partial.write(bytes) != bytes.size())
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
    if (!staging && reply->operation() == QNetworkAccessManager::HeadOperation) {
        const auto target = reply->url().resolved(reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl());
        const auto tag = target.fileName();
        if (reply->error() == QNetworkReply::NoError && (status == 302 || status == 301 || status == 307 || status == 308) &&
            versionPattern.match(tag).hasMatch() && target == QUrl(releases + "tag/" + tag)) {
            release.version = tag.mid(1);
            if (QVersionNumber::fromString(release.version) <= QVersionNumber::fromString(WaveTraceRelease::version)) {
                deadline.stop();
                return setPhase("current", "当前没有可用更新。");
            }
        }
        // 仅信任固定仓库的 API 提供的资产和校验值，不跟随任意跳转下载。
        metadata.clear();
        return request(QUrl(api + "latest"));
    }
    if (status == 429 || (status == 403 && (reply->rawHeader("X-RateLimit-Remaining") == "0" ||
                                           reply->hasRawHeader("Retry-After")))) {
        const auto now = QDateTime::currentSecsSinceEpoch();
        const auto retry = reply->rawHeader("Retry-After").toLongLong();
        const auto reset = retry > 0 && retry <= 86400 ? now + retry : reply->rawHeader("X-RateLimit-Reset").toLongLong();
        if (reset > now && reset - now <= 86400)
            return fail("GitHub 请求次数已达上限，请在 " +
                        QDateTime::fromSecsSinceEpoch(reset).toString("HH:mm:ss") + " 后重试。");
        return fail("GitHub 请求次数已达上限，请稍后重试。");
    }
    if (status == 403)
        return fail("GitHub 拒绝了访问，请检查网络或打开发布页。");
    if (reply->error() != QNetworkReply::NoError)
        return fail("无法获取更新，请检查网络连接或稍后重试。");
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
    if (received != release.size || !partial.flush())
        return fail("下载不完整，请重新检查更新。");
    partial.close();
    saveDownload();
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
    partial.close();
    staging.reset();
}

void Updater::fail(const QString &reason) {
    stopTransfer();
    executable.clear();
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

void Updater::saveDownload() {
    bool valid;
    {
        QFile file(partial.fileName());
        valid = verified(file, release);
    }
    // Windows 需要先关闭校验文件，才能移除损坏的临时安装包。
    if (!valid)
        return fail("安装包大小或 SHA-256 校验失败，请重新下载。");
    // QFile::rename 不覆盖目标目录中下载期间出现的同名文件。
    if (!QFile::rename(partial.fileName(), destination))
        return fail("无法保存安装包，请检查目录权限或同名文件。");
    staging.reset();
    markReady();
}

void Updater::markReady() {
    executable = destination;
    progress = 100;
    setPhase("ready", "安装包已通过 SHA-256 校验，点击“运行安装程序”继续。");
}

void Updater::launchSetup() {
    if (phase != "ready" || executable.isEmpty())
        return;
    const QFileInfo fileInfo(executable);
    if (!fileInfo.isFile() || fileInfo.isSymLink() || fileInfo.fileName() != release.url.fileName())
        return fail("安装包已移动或被替换，请重新下载。");
#ifdef Q_OS_WIN
    ReadLock lock(executable);
    if (lock.handle == INVALID_HANDLE_VALUE)
        return fail("无法锁定安装包，请检查文件后重试。");
#endif
    QFile file(executable);
    if (!verified(file, release))
        return fail("安装包大小或 SHA-256 校验失败，已阻止启动。");
#ifdef Q_OS_MACOS
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(executable)))
        return setPhase("ready", "无法打开磁盘映像，请在下载目录中手动打开。");
    setPhase("launched", "已打开磁盘映像。退出 WaveTrace 后，将应用拖入应用程序文件夹。");
#else
    if (!QProcess::startDetached(executable, {}, fileInfo.absolutePath()))
        return setPhase("ready", "启动失败，可打开下载目录手动运行安装程序。");
    setPhase("launched", "安装程序已启动，请按安装向导提示完成更新。");
#endif
}
} // namespace WaveUpdate
