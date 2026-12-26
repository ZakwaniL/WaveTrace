#include "app/window.h"
#include "release.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("WaveTrace");
    // 独立的应用标识隔离 QSettings 和 WebView2 的本机数据。
    QCoreApplication::setApplicationName(WaveTraceRelease::applicationId);
    QCoreApplication::setApplicationVersion(WaveTraceRelease::version);
    QGuiApplication::setApplicationDisplayName("WaveTrace");
    QApplication::setStyle("Fusion");
    QFont font("Microsoft YaHei UI");
    font.setPixelSize(13);
    app.setFont(font);
    auto args = app.arguments();
    auto w = new Workbench;
    w->show();
    if (args.size() > 1 && !args[1].startsWith("-"))
        w->openFile(args[1]);
    return app.exec();
}
