#include "session_bridge.h"
#include "app/window.h"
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
    // 检查偏好独立于具体版本的工作台配置，升级后仍尊重用户的选择。
    return QSettings(QStringLiteral("WaveTrace"), QStringLiteral("Updates"));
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
    // 自检、截图和临时会话始终离线，不触碰日常使用的更新设置。
    if (owner->temporary || QStandardPaths::isTestModeEnabled())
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
        updateSettings().setValue("checkOnStartup", request["enabled"].toBool());
        publishUpdate();
    } else if (action == "check") {
        if (phase == "downloading" || phase == "checking")
            return;
        updateSettings().setValue("lastCheck", QDateTime::currentSecsSinceEpoch());
        updater->check(false);
    } else if (action == "cancel") {
        updater->cancel();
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
