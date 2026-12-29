#include "session_bridge.h"
#include "app/operation_log.h"
#include "app/window.h"
#include "web_dialog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QStandardPaths>
#include <QUrl>

void SessionBridge::publishDiagnostics() {
    // 原生表单显示期间只接受表单操作。等表单退出后再询问，避免用户的选择被忽略。
    if (WebDialog::current(owner))
        return;
    const bool temporary = owner->temporary || QCoreApplication::instance()->property("cliSession").toBool();
    const QJsonObject status{{"type", "diagnostics"}, {"prompt", !temporary && OperationLog::needsChoice()},
                             {"enabled", OperationLog::enabled()}, {"available", OperationLog::available()},
                             {"temporary", temporary}};
    if (status != lastDiagnostics) {
        lastDiagnostics = status;
        emit message(status);
    }
    if (updatesDeferred && !status.value("prompt").toBool())
        initializeUpdates();
}

void SessionBridge::diagnostics(const QJsonObject &request) {
    const auto action = request["action"].toString();
    if (action == "status") {
        lastDiagnostics = {};
        return publishDiagnostics();
    }
    if (action == "set") {
        const auto value = request["enabled"];
        if (!value.isBool() || owner->temporary || cliAction ||
            QCoreApplication::instance()->property("cliSession").toBool())
            return publishDiagnostics();
        const bool ok = OperationLog::setEnabled(value.toBool());
        if (!ok)
            lastDiagnostics = {}; // 失败时也需要还原页面上用户刚刚勾选的开关。
        publishDiagnostics();
        if (!ok)
            notice("无法保存日志设置，请检查本机应用数据目录和设置的写入权限");
        return;
    }
    if (action == "scriptError" || action == "rejection") {
        if (action == "scriptError")
            OperationLog::record(QStringLiteral("界面脚本异常"),
                                 {{"line", request["line"].toInt()}, {"column", request["column"].toInt()}});
        else
            OperationLog::record(QStringLiteral("界面异步任务异常"));
        return;
    }
    if (action != "open" && action != "export")
        return;
    const auto logs = OperationLog::directory();
    if (logs.isEmpty() || !OperationLog::available())
        return notice("最近 7 天没有可用的操作日志");
    if (action == "open") {
        OperationLog::record(QStringLiteral("打开日志目录"));
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(logs)))
            notice("无法打开日志目录，请在文件管理器中查看 " + QDir::toNativeSeparators(logs));
        return;
    }

    // 路径只能由用户在系统保存对话框中选择，前端不接触日志内容。
    const QDir downloads(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    const auto name = "WaveTrace-logs-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".log";
    const auto path = QFileDialog::getSaveFileName(owner, tr("导出最近 7 天的操作日志"),
                                                    downloads.filePath(name), tr("日志文件 (*.log)"));
    if (path.isEmpty())
        return;
    OperationLog::record(QStringLiteral("导出操作日志"));
    if (!OperationLog::exportTo(path)) {
        OperationLog::record(QStringLiteral("导出日志失败"));
        return notice("日志导出失败，请在自动日志目录以外选择可写的位置");
    }
    notice("已导出最近 7 天的操作日志", false);
}
