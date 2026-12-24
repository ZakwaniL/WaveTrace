#pragma once

class QApplication;
class QString;

// --screens 专用入口。只在独立的测试进程中运行，不在桌面应用中注册脚本或命令。
class WebCapture final {
public:
    static int run(QApplication &app, const QString &directory);
};
