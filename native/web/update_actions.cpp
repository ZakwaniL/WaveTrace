#include "session_bridge.h"
#include "app/window.h"
#include "update/updater.h"

#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QProcess>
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
        if (phase == "downloading" || phase == "installing" || phase == "checking")
            return;
        updateSettings().setValue("lastCheck", QDateTime::currentSecsSinceEpoch());
        updater->check(false);
    } else if (action == "cancel") {
        updater->cancel();
    } else if (action == "install" && phase == "available") {
        // 目录必须由本机选择，网页不能指定下载地址、安装路径或启动命令。
        const QString location = QFileDialog::getExistingDirectory(
            owner, tr("选择新版安装位置（会新建独立的版本目录）"),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
        if (!location.isEmpty())
            updater->download(location);
        else
            publishUpdate();
    } else if (phase == "installed" && (action == "folder" || action == "launch")) {
        const QFileInfo file(updater->installedExe());
        if (!file.isFile() || file.isSymLink() || file.fileName() != "WaveTrace.exe")
            return notice("找不到已安装的程序，请重新检查更新。");
        if (action == "folder") {
            if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath())))
                notice("无法打开安装目录。");
        } else if (!QProcess::startDetached(file.absoluteFilePath(), {}, file.absolutePath())) {
            notice("无法启动新版，请打开安装目录检查文件。");
        }
    }
}
