#include "app/window.h"
#include "release.h"
#ifdef Q_OS_WIN
#include "tests/web_capture.h"
#endif
#include <cstdio>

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
    if (args.contains("--screens")) {
        // 只接受显式的独立命令，缺少目录时不能退回正常启动并恢复用户工程。
        if (args.size() != 3 || args[1] != "--screens" || args[2].trimmed().isEmpty() ||
            args[2].startsWith('-')) {
            std::fputs("Usage: WaveTrace --screens <directory>\n", stderr);
            return 2;
        }
#ifdef Q_OS_WIN
        return WebCapture::run(app, args[2]);
#else
        std::fputs("Screenshots require Windows and WebView2.\n", stderr);
        return 2;
#endif
    }
    if (args.contains("--self-test")) {
        QStandardPaths::setTestModeEnabled(true);
        Workbench w(true);
        QString error;
        bool ok = w.selfTest(error);
        auto result = ok ? QByteArray("PASS\n") : ("FAIL " + error + "\n").toUtf8();
        std::fwrite(result.data(), 1, result.size(), stdout);
        if (args.contains("--report")) {
            QFile report(args.value(args.indexOf("--report") + 1));
            if (report.open(QIODevice::WriteOnly))
                report.write(result);
        }
        if (!ok)
            return 1;
        return 0;
    }
    auto w = new Workbench;
    w->show();
    if (args.size() > 1 && !args[1].startsWith("-"))
        w->openFile(args[1]);
    return app.exec();
}
