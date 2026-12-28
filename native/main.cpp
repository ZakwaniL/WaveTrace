#include "app/window.h"
#include "app/operation_log.h"
#include "release.h"
#include "eda/cpp/worker.h"
#include "transport/mqtt_broker.h"
#include <cstring>

int main(int argc, char **argv) {
#ifdef Q_OS_MACOS
    if (argc == 2 && std::strcmp(argv[1], "--mqtt-worker") == 0) {
        QCoreApplication worker(argc, argv);
        return MqttBroker::runWorker();
    }
#endif
    if (argc == 2 && std::strcmp(argv[1], "--eda-worker") == 0) {
        QCoreApplication worker(argc, argv);
        return EdaCpp::runWorker();
    }
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("WaveTrace");
    // 独立的应用标识隔离 QSettings 和 WebView2 的本机数据。
    QCoreApplication::setApplicationName(WaveTraceRelease::applicationId);
    QCoreApplication::setApplicationVersion(WaveTraceRelease::version);
    QGuiApplication::setApplicationDisplayName("WaveTrace");
    QApplication::setStyle("Fusion");
#ifdef Q_OS_MACOS
    QFont font = app.font();
#else
    QFont font("Microsoft YaHei UI");
#endif
    font.setPixelSize(13);
    app.setFont(font);
    auto args = app.arguments();
    // CLI 新建的独立联调进程不读写日常工作区，也不继承已保存的自动化任务。
    std::unique_ptr<QTemporaryDir> isolated;
    if (args.contains("--cli-session")) {
        isolated = std::make_unique<QTemporaryDir>();
        if (!isolated->isValid())
            return 2;
        app.setProperty("cliSession", true);
    }
    // 日志偏好跨版本、跨窗口共用。CLI 切换到临时工作区之前先取得只读的全局选择。
    const auto localData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (!localData.isEmpty())
        OperationLog::start(QDir(localData).filePath("logs"));
    if (isolated) {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        for (auto scope : {QSettings::UserScope, QSettings::SystemScope})
            QSettings::setPath(QSettings::IniFormat, scope, isolated->path());
        app.setProperty("cliDataDir", isolated->path());
        QGuiApplication::setApplicationDisplayName("WaveTrace · CLI");
    }
    auto w = new Workbench;
    w->show();
    if (args.size() > 1 && !args[1].startsWith("-"))
        w->openFile(args[1]);
    const int result = app.exec();
    OperationLog::finish();
    return result;
}
