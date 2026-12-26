#include "web_capture.h"
#include "app/widgets_p.h"
#include "app/window.h"
#include "web/session_bridge.h"
#include "web/web_host.h"
#include <cmath>
#include <cstdio>
#include <iterator>

namespace {
struct Scene {
    const char *name;
    const char *design;
    int group = -1;
    int tab = 0;
    const char *view = nullptr;
    const char *layout = nullptr;
};

// 场景、文件名与操作顺序只由 C++ 决定。固定截图顺序，便于对比各主题的离线状态。
constexpr Scene scenes[] = {{"web-workbench.png", "mist"},
                            {"web-night.png", "night"},
                            {"web-mqtt.png", "mist", -1, 0, "mqtt"},
                            {"web-tcp.png", "mist", -1, 0, "tcp"},
                            {"web-udp.png", "mist", -1, 0, "udp"},
                            {"web-ble.png", "mist", -1, 0, "ble"},
                            {"web-catalog.png", "mist", -1, 0, "tools"},
                            {"web-serial-rate.png", "mist", -1, 0, "serialRate"},
                            {"web-axes.png", "mist", WorkbenchUi::Analysis, 1},
                            {"web-trace.png", "mist", WorkbenchUi::Analysis, 0},
                            {"web-tools.png", "mist", WorkbenchUi::Toolbox, 2},
                            {"web-terminal-example.png", "mist", -1, 0, "terminal", "split"},
                            {"web-terminal-wave.png", "mist", -1, 0, "terminal", "scope"},
                            {"web-terminal-axis.png", "mist", -1, 0, "terminal", "axis"},
                            {"web-terminal-all.png", "mist", -1, 0, "terminal", "all"},
                            {"web-terminal-spectrum.png", "mist", -1, 0, "terminal", "fftLog"},
                            {"web-spectrum.png", "mist", WorkbenchUi::Analysis, 2},
                            {"web-terminal-log.png", "night", -1, 0, "terminal", "log"},
                            {"web-terminal-no-time.png", "mist", -1, 0, "terminal", "log"}};

int error(const QString &reason) {
    std::fprintf(stderr, "WaveTrace --screens: %s\n", qUtf8Printable(reason));
    return 1;
}

bool savePreview(const QString &path, const QByteArray &png) {
    // WebView2 可能在渲染进程尚未提交首帧时返回纯色位图。禁止覆盖已有的有效截图。
    const auto image = QImage::fromData(png, "PNG");
    if (image.width() < 640 || image.height() < 360 || QFileInfo(path).isSymLink())
        return false;
    QSet<QRgb> colors;
    for (int y = 0; y < image.height() && colors.size() < 32; y += 16)
        for (int x = 0; x < image.width(); x += 16)
            colors.insert(image.pixel(x, y));
    if (colors.size() < 32)
        return false;
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(png) == png.size() && file.commit();
}
} // namespace

int WebCapture::run(QApplication &app, const QString &directory) {
    if (app.platformName() != "windows")
        return error("WebView2 需要 Windows 窗口句柄，请使用默认 Qt 平台");
    if (!QDir().mkpath(directory))
        return error("无法创建截图目录");
    const QDir output(QDir(directory).absolutePath());

    // 临时工作台不恢复或保存工程。测试模式跳过串口枚举，并隔离 WebView2 的用户目录。
    QStandardPaths::setTestModeEnabled(true);
    app.setOrganizationName("WaveTraceTests");
    app.setApplicationName("WebCapture");
    app.setQuitOnLastWindowClosed(false);
    Workbench window(true);
    window.setAttribute(Qt::WA_DontShowOnScreen);
    window.resize(1440, 900);
    window.design = scenes[0].design;
    window.setupDashboard();
    auto *host = qobject_cast<WebHost *>(window.centralWidget());
    auto *session = window.webSession;
    if (!host || !session || !QObject::disconnect(host, &WebHost::message, session, &SessionBridge::handle))
        return error("无法隔离截图工作台");
    QObject::disconnect(host, &WebHost::failed, &window, nullptr);

    QObject guard;
    const auto fail = [&](const QString &reason) { app.exit(error(reason)); };
    QObject::connect(host, &WebHost::failed, &guard, fail);
    QTimer::singleShot(45000, &guard, [&] { fail("截图超时"); });

    // 从离线工作台直接截图，不连接设备，也不等待采样数据。
    QObject::connect(
        host, &WebHost::message, &guard,
        [&](const QJsonObject &msg) {
            if (msg["type"] != "ready")
                return;
            session->handle({{"type", "ready"}});
            QTimer::singleShot(550, host, &WebHost::capturePreview);
        },
        Qt::SingleShotConnection);

    int index = 0;
    QByteArray previous;
    QObject::connect(host, &WebHost::previewReady, &guard, [&](const QByteArray &png) {
        const auto path = output.filePath(scenes[index].name);
        if (png == previous || !savePreview(path, png))
            return fail("未能获取或写入新画面 " + path);
        previous = png;
        if (++index == int(std::size(scenes)))
            return app.exit(0);
        const auto &next = scenes[index];
        QJsonObject options{{"type", "options"}, {"design", next.design}};
        if (next.view && QByteArrayView(next.view) == "tools")
            options["pins"] = QJsonArray{"5-2", "2-1", "tcp"};
        if (next.layout) {
            options["layout"] = next.layout;
            options["timestamps"] = QByteArrayView(next.name) != "web-terminal-no-time.png";
            session->handle({{"type", "page"}, {"group", -1}});
            if (QByteArrayView(next.layout) == "split") {
                options["pins"] = QJsonArray{};
                session->handle({{"type", "mode"}, {"mode", "text"}});
                window.analysis->setSettings({{"fftField","roll"},{"fftRate",25.0},{"fftSize",1024}});
                // 仅在 --screens 的临时会话中生成离线样例，走实际解帧和姿态计算路径。
                for (int i = 0; i < 1024; ++i) {
                    const double t = (i - 773) * .04;
                    const auto row = QString("roll=%1,pitch=%2,yaw=%3\r\n")
                                         .arg(21 * std::sin(t * 2.63) + 3 * std::sin(t * 4.7), 0, 'f', 2)
                                         .arg(12 * std::cos(t * 1.84) - 5, 0, 'f', 2)
                                         .arg(29 * std::sin(t * .74) + 4, 0, 'f', 2);
                    window.ingest({1780000000000LL + i * 40, "RX", row.toUtf8(), {}});
                    if (i % 80 == 79)
                        session->handle({{"type", "options"}});
                }
            }
        }
        session->handle(options);
        if (next.view)
            host->send({{"type", "home"}, {"view", QString::fromLatin1(next.view)}});
        if (next.group >= 0)
            session->handle({{"type", "page"}, {"group", next.group}, {"tab", next.tab}});
        // WebView2 需要先处理状态变更和画布重绘，再捕获实际合成结果。
        QTimer::singleShot(600, host, &WebHost::capturePreview);
    });
    window.show();
    const int result = app.exec();
    return result == 0 && index == int(std::size(scenes)) ? 0 : 1;
}
