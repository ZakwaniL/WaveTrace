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
#include <QSettings>
#include <QVersionNumber>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace WaveUpdate {
namespace {
const QString api = QStringLiteral("https://api.github.com/repos/ZakwaniL/WaveTrace/releases/");
const QString releases = QStringLiteral("https://github.com/ZakwaniL/WaveTrace/releases/");
const QUrl manifestUrl(releases + "latest/download/update.json");
const QUrl pageUrl(releases + "latest");
const QUrl apiUrl(api + "latest");
const QRegularExpression versionPattern(
    R"(\Av(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\.(?:0|[1-9][0-9]{0,8})\z)");
#if defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
const QString packageSuffix = QStringLiteral("-macos-arm64.dmg");
#elif defined(Q_OS_MACOS)
const QString packageSuffix = QStringLiteral("-macos-x86_64.dmg");
#else
const QString packageSuffix = QStringLiteral("-windows-x64-Setup.exe");
#endif
constexpr qint64 maxManifest = 32 * 1024;
constexpr qint64 cacheSeconds = 5 * 60;
constexpr qint64 maxMetadata = 1024 * 1024;
constexpr qint64 maxPackage = 256 * 1024 * 1024;

bool validDigest(const QString &digest) {
    static const QRegularExpression pattern(R"(\A[0-9a-fA-F]{64}\z)");
    return pattern.match(digest).hasMatch();
}

bool fresh(qint64 saved, qint64 now) {
    return saved > 0 && saved <= now && now - saved < cacheSeconds;
}

QString retryMessage(qint64 until) {
    return "GitHub 暂时限流，可在 " + QDateTime::fromSecsSinceEpoch(until).toString("HH:mm:ss") +
           " 后重试，或打开发布页。";
}

// 各来源独立等待。备用 API 达到上限时，仍可正常获取静态清单和安装包。
qint64 retryTime(const QNetworkReply *reply, int status, qint64 now) {
    const bool exhausted = reply->rawHeader("X-RateLimit-Remaining") == "0";
    if (status != 429 && !(status == 403 && (exhausted || reply->hasRawHeader("Retry-After"))))
        return 0;
    const auto after = reply->rawHeader("Retry-After");
    auto wait = after.toLongLong();
    if (wait <= 0 && !after.isEmpty()) {
        const auto date = QDateTime::fromString(QString::fromLatin1(after), Qt::RFC2822Date);
        if (date.isValid())
            wait = date.toSecsSinceEpoch() - now;
    }
    const auto reset = reply->rawHeader("X-RateLimit-Reset").toLongLong();
    if (exhausted && reset > now)
        wait = qMax(wait, reset - now);
    return now + (wait > 0 && wait <= 86400 ? wait : 60);
}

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
    connect(&deadline, &QTimer::timeout, this, [this] {
        if (staging)
            fail("下载超时，请检查网络后重试。");
        else
            checkFailed("检查更新超时，请稍后重试。");
    });
}

Updater::~Updater() {
    stopTransfer();
}

QJsonObject Updater::state() const {
    return {{"phase", phase},
            {"current", WaveTraceRelease::version},
            {"latest", release.version},
            {"summary", release.notes},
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

// 清单只能描述本仓库的三个正式安装包，不能指定其他下载主机或文件路径。
QString Updater::parseManifest(const QJsonObject &json, const QString &expectedTag, Release &result) {
    result = {};
    const auto version = json["version"].toString();
    const auto tag = "v" + version;
    const auto notes = json["notes"].toString().trimmed();
    const auto packages = json["packages"].toArray();
    if (json["schema"].toInteger() != 1 || !versionPattern.match(tag).hasMatch() ||
        (!expectedTag.isEmpty() && tag != expectedTag) || notes.isEmpty() ||
        notes.toUtf8().size() > 1024 || packages.size() != 3)
        return "更新清单格式或版本无效。";

    const auto prefix = "WaveTrace-" + tag;
    QStringList expected{prefix + "-windows-x64-Setup.exe", prefix + "-macos-arm64.dmg", prefix + "-macos-x86_64.dmg"};
    Release candidate;
    for (const auto &item : packages) {
        const auto obj = item.toObject();
        const auto name = obj["name"].toString();
        const auto url = releases + "download/" + tag + "/" + name;
        const auto size = obj["size"].toInteger();
        const auto digest = obj["sha256"].toString();
        if (!expected.removeOne(name) || obj["url"] != url || size <= 0 || size > maxPackage || !validDigest(digest))
            return "更新清单的安装包信息不完整或与仓库不匹配。";
        if (name == prefix + packageSuffix)
            candidate = {version, QUrl(url), QByteArray::fromHex(digest.toLatin1()), size, notes};
    }
    if (candidate.url.isEmpty())
        return "没有适用于当前系统的安装包。";
    if (QVersionNumber::fromString(version) > QVersionNumber::fromString(WaveTraceRelease::version))
        result = candidate;
    else
        result.version = version;
    return {};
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
    if (asset["state"] != "uploaded" || asset["browser_download_url"] != url)
        return "未找到适用于当前系统的正式更新包。";
    if (size <= 0 || size > maxPackage || !digest.startsWith("sha256:") || !validDigest(digest.mid(7)))
        return "更新包缺少有效的大小或 SHA-256 校验信息。";
    result = {version, QUrl(url), QByteArray::fromHex(digest.mid(7).toLatin1()), size, {}};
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
    // 磁盘只记“本版本已是最新”和检查时间，下载地址和 SHA-256 不从本地配置恢复。
    const auto now = QDateTime::currentSecsSinceEpoch();
    QSettings settings;
    if (fresh(cachedAt, now)) {
        release = cachedRelease;
        return checked(true);
    }
    if (settings.value("updates/currentVersion").toString() == WaveTraceRelease::version &&
        fresh(settings.value("updates/currentAt").toLongLong(), now)) {
        release.version = WaveTraceRelease::version;
        return checked(true);
    }
    manifestTag.clear();
    setPhase("checking", "正在检查正式版本…");
    checkSource(Source::Manifest);
}

void Updater::checked(bool cached) {
    deadline.stop();
    metadata.clear();
    const bool current = release.url.isEmpty();
    if (!cached) {
        cachedRelease = release;
        cachedAt = QDateTime::currentSecsSinceEpoch();
        QSettings settings;
        if (current && release.version == WaveTraceRelease::version) {
            settings.setValue("updates/currentVersion", release.version);
            settings.setValue("updates/currentAt", cachedAt);
        } else {
            settings.remove("updates/currentAt");
        }
    }
    const auto text = current ? QStringLiteral("当前没有可用更新") : "发现新版本 " + release.version;
    setPhase(current ? "current" : "available", text + (cached ? "（5 分钟内的检查结果）" : "。"));
}

void Updater::checkSource(Source next) {
    source = next;
    redirects = 0;
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto retry = QSettings().value(retryKey()).toLongLong();
    if (retry > now && retry - now <= 86400)
        return checkFailed(retryMessage(retry));
    // 每一段都有独立时间预算，静态服务器失联也能走完备用检查。
    deadline.start(source == Source::Page ? 5000 : 10000);
    request(source == Source::Manifest ? manifestUrl : source == Source::Page ? pageUrl : apiUrl);
}

QString Updater::retryKey() const {
    return source == Source::Api ? QStringLiteral("updates/apiRetryAt") : QStringLiteral("updates/githubRetryAt");
}

void Updater::checkFailed(const QString &reason) {
    stopTransfer();
    if (source == Source::Manifest)
        return checkSource(Source::Page);
    if (source == Source::Page)
        return checkSource(Source::Api);
    fail(reason);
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
    source = Source::Package;
    deadline.start(10 * 60 * 1000);
    request(release.url);
    setPhase("downloading", "正在下载安装包…");
}

void Updater::request(const QUrl &url) {
    if (!network)
        network = new QNetworkAccessManager(this);
    metadata.clear();
    received = 0;
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", QByteArray("WaveTrace/") + WaveTraceRelease::version);
    req.setRawHeader("Accept-Encoding", "identity");
    const bool probe = source == Source::Page;
    req.setRawHeader("Accept", source == Source::Api ? "application/vnd.github+json" :
                                probe ? "text/html" : "application/octet-stream");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    req.setTransferTimeout(20000);
    auto *reply = active = probe ? network->head(req) : network->get(req);
    reply->setReadBufferSize(128 * 1024);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] { read(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finish(reply); });
}

void Updater::read(QNetworkReply *reply) {
    if (reply != active)
        return;
    const bool ok = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
    const qint64 limit = staging ? release.size : source == Source::Manifest ? maxManifest : maxMetadata;
    while (reply->bytesAvailable()) {
        const auto bytes = reply->read(64 * 1024);
        if (!ok) {
            if (bytes.isEmpty())
                break;
            continue;
        }
        if (bytes.isEmpty() || (received += bytes.size()) > limit) {
            if (staging)
                return fail("服务器返回的数据大小异常，已停止更新。");
            return checkFailed("更新信息过大，已停止检查。");
        }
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

void Updater::finishCheck(QNetworkReply *reply, int status) {
    const auto now = QDateTime::currentSecsSinceEpoch();
    if (const auto until = retryTime(reply, status, now)) {
        QSettings().setValue(retryKey(), until);
        return checkFailed(retryMessage(until));
    }
    if (reply->error() != QNetworkReply::NoError)
        return checkFailed("无法获取更新，请检查网络或打开发布页。");

    const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
    const auto location = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
    const auto target = reply->url().resolved(location);
    if (source == Source::Page) {
        const auto tag = target.fileName();
        if (redirect && versionPattern.match(tag).hasMatch() && target == QUrl(releases + "tag/" + tag)) {
            release.version = tag.mid(1);
            if (QVersionNumber::fromString(release.version) <= QVersionNumber::fromString(WaveTraceRelease::version))
                return checked(false);
        }
        return checkSource(Source::Api);
    }
    if (source == Source::Manifest && redirect) {
        // GitHub 的固定入口先定位到带版本的附件，再转向临时的资产地址。
        if (++redirects > 3 || location.isEmpty())
            return checkFailed("更新清单的跳转异常。");
        if (reply->url() == manifestUrl && target.host() == "github.com") {
            const auto tag = target.path().section('/', -2, -2);
            if (!versionPattern.match(tag).hasMatch() || target != QUrl(releases + "download/" + tag + "/update.json"))
                return checkFailed("已阻止不受信任的更新清单跳转。");
            manifestTag = tag;
        } else if (!allowedRedirect(target)) {
            return checkFailed("已阻止不受信任的更新清单跳转。");
        }
        return request(target);
    }
    if (status != 200)
        return checkFailed("更新服务器响应异常。");
    const auto json = QJsonDocument::fromJson(metadata).object();
    Release candidate;
    const auto error = source == Source::Manifest ? parseManifest(json, manifestTag, candidate)
                                                  : parseRelease(json, candidate);
    if (!error.isEmpty())
        return checkFailed(error);
    if (source == Source::Api && !release.version.isEmpty() && release.version != candidate.version)
        return fail("发布页与更新信息的版本不一致，请稍后重试。");
    release = candidate;
    checked(false);
}

void Updater::finish(QNetworkReply *reply) {
    read(reply);
    if (active != reply)
        return;
    active = nullptr;
    reply->deleteLater();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!staging)
        return finishCheck(reply, status);
    if (const auto until = retryTime(reply, status, QDateTime::currentSecsSinceEpoch()))
        return fail(retryMessage(until));
    if (status == 403)
        return fail("GitHub 拒绝了访问，请检查网络或打开发布页。");
    if (reply->error() != QNetworkReply::NoError)
        return fail("无法获取更新，请检查网络连接或稍后重试。");
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        const auto next = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (++redirects > 3 || !allowedRedirect(next))
            return fail("已阻止不受信任的更新包重定向。");
        return request(next);
    }
    deadline.stop();
    if (status != 200)
        return fail("更新服务器响应异常。");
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
    cachedAt = 0;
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
