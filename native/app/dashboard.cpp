#include "window.h"
#include "web/session_bridge.h"
#ifdef WAVETRACE_CLI
#include "cli/control.h"
#endif

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
#include "web/web_host.h"
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <QMessageBox>
#endif

namespace {
QString resource(const QString &name) {
    QFile file(":/frontend/" + name);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString{};
}

// 只内联随程序编译的静态资源。串口数据始终通过 JSON 消息传递，不参与拼接页面。
QString dashboardHtml() {
    QString html = resource("index.html");
    html.replace("<!-- styles -->", "<style>" + resource("workbench.css") + resource("studio.css") +
                                        resource("designs.css") + resource("controls.css") +
                                        resource("update.css") + resource("mqtt.css") +
                                        resource("motion.css") + resource("channels.css") +
                                        resource("panes.css") + resource("scope-guides.css") +
                                        resource("angle-guides.css") + resource("spectrum.css") +
                                        resource("serial-rate.css") + resource("eda.css") + resource("eda-viewer.css") +
                                        resource("http.css") + resource("labs.css") + resource("rtos.css") + resource("ota.css") +
                                        resource("network-lab.css") + "</style>");
    QString scripts;
    for (const auto *name : {"icons.js", "scope-guides.js", "angle-guides.js", "scope.js",
                             "attitude.js", "terminal.js", "canvas.js", "baud.js",
                             "glyph.js", "forms.js", "calculators.js", "studio.js", "designs.js",
                             "update.js", "motion.js", "mqtt.js", "channels.js", "spectrum.js",
                             "panes.js", "serial-rate.js", "eda-drawing.js", "eda-model.js",
                             "eda-step-mesh.js", "eda-step.js", "eda-viewer.js",
                             "eda.js", "http-transfer.js", "http-scripts.js", "http.js",
                             "ota.js", "network-lab.js", "relay.js", "rtos.js", "labs.js", "cli.js", "app.js"}) {
        scripts += "<script>" + resource(name) + "</script>\n";
    }
    html.replace("<!-- scripts -->", scripts);
    return html;
}
} // namespace
#endif

void Workbench::setupDashboard() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    auto host = new WebHost(this);
    setCentralWidget(host);
    webSession = new SessionBridge(this);
#ifdef WAVETRACE_CLI
    auto control = new LocalControl(this, webSession);
    connect(host, &WebHost::message, control, &LocalControl::fromView);
#else
    connect(host, &WebHost::message, webSession, &SessionBridge::handle);
#endif
    connect(webSession, &SessionBridge::message, host, &WebHost::send);
    connect(host, &WebHost::failed, this, [this](const QString &reason) {
        webSession->setActive(false);
#ifdef Q_OS_WIN
        const auto text =
            QStringLiteral("无法启动工作台，请检查 Microsoft Edge WebView2 运行时。\n") + reason;
        MessageBoxW(reinterpret_cast<HWND>(winId()), text.toStdWString().c_str(), L"WaveTrace", MB_ICONERROR);
#else
        QMessageBox::critical(this, QStringLiteral("WaveTrace"), QStringLiteral("无法启动工作台。\n") + reason);
#endif
        close();
    });
    webSession->setActive(true);
    QTimer::singleShot(0, host, [host] { host->start(dashboardHtml()); });
#endif
}
