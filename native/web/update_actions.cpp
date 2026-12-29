#include "session_bridge.h"
#include "app/window.h"
#include "app/operation_log.h"
#include "web_dialog.h"
#include "release.h"
#include "update/release_notes.h"
#include "update/updater.h"

#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

namespace {
QSettings updateSettings() {
    // 更新偏好和启动版本跨窗口、跨版本保留。
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                     QStringLiteral("WaveTrace"), QStringLiteral("DesktopUpdates"));
}

bool autoEnabled() {
    return updateSettings().value("checkOnStartup", true).toBool();
}

void checkWhenDue(WaveUpdate::Updater *service) {
    if (!autoEnabled() || service->state().value("phase") != "idle")
        return;
    const auto now = QDateTime::currentSecsSinceEpoch();
    auto settings = updateSettings();
    const auto last = settings.value("lastCheck", 0).toLongLong();
    if (now >= last && now - last < 24 * 60 * 60)
        return;
    settings.setValue("lastCheck", now);
    service->check(true);
}
} // namespace

void SessionBridge::initializeUpdates() {
    const QString current = WaveTraceRelease::version;
    static const auto notes = WaveUpdate::releaseNotes(current);
    const bool regular = !owner->temporary && !qApp->property("cliSession").toBool();
    updatesDeferred = regular && (WebDialog::current(owner) || OperationLog::needsChoice());
    if (!notes.isEmpty()) {
        bool show = false;
        if (regular && !updater) {
            auto settings = updateSettings();
            show = WaveUpdate::claimReleaseNotes(settings, current, updatesDeferred);
        }
        if (!updatesDeferred)
            emit message({{"type", "releaseNotes"}, {"current", current}, {"notes", notes}, {"show", show}});
    }
    if (!regular || updatesDeferred)
        return;
    if (!updater) {
        // 多个工作台共享同一次请求和下载。关闭其中一个窗口不会中断其它窗口。
        static auto *service = new WaveUpdate::Updater(qApp);
        updater = service;
        connect(updater, &WaveUpdate::Updater::changed, this, &SessionBridge::publishUpdate);
        QTimer::singleShot(4000, this, [this] {
            if (active && ready)
                checkWhenDue(updater);
        });
    }
    publishUpdate();
}

void SessionBridge::publishUpdate() {
    if (!active || !ready || !updater)
        return;
    auto state = updater->state();
    state.insert("type", "update");
    state.insert("autoCheck", autoEnabled());
    emit message(state);
}

void SessionBridge::updateAction(const QJsonObject &request) {
    if (!updater)
        return;
    const auto action = request["action"].toString();
    const auto phase = updater->state().value("phase").toString();
    if (action == "toggleAuto" && request["enabled"].isBool()) {
        auto settings = updateSettings();
        settings.setValue("checkOnStartup", request["enabled"].toBool());
        settings.sync();
        updater->refreshPreferences();
        if (settings.status() != QSettings::NoError)
            notice("无法保存更新偏好，请检查本机设置的写入权限。");
    } else if (action == "check") {
        if (phase == "downloading" || phase == "checking")
            return;
        updateSettings().setValue("lastCheck", QDateTime::currentSecsSinceEpoch());
        updater->check(false);
    } else if (action == "cancel") {
        updater->cancel();
    } else if (action == "releases" && phase == "error") {
        if (!QDesktopServices::openUrl(QUrl("https://github.com/ZakwaniL/WaveTrace/releases/latest")))
            notice("无法打开 GitHub 发布页。");
    } else if (action == "download" && phase == "available") {
        // 目录必须由本机选择，网页不能指定下载地址、保存路径或启动命令。
        const QString location = QFileDialog::getExistingDirectory(
            owner, tr("选择安装包的下载目录"),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
        if (!location.isEmpty())
            updater->download(location);
        else
            publishUpdate();
    } else if (action == "launch" && phase == "ready") {
        updater->launchSetup();
    } else if (action == "folder" && (phase == "ready" || phase == "launched")) {
        const QFileInfo file(updater->setupPath());
        if (!file.isFile() || file.isSymLink())
            return notice("找不到安装包，请重新检查更新。");
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath())))
            notice("无法打开下载目录。");
    }
}
