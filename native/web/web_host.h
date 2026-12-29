#pragma once

#include <QJsonObject>
#include <QWidget>
#include <memory>

// 仅承载应用内置文档。业务层与网页间只传递 JSON，不暴露任意脚本执行接口。
class WebHost final : public QWidget {
    Q_OBJECT
public:
    static constexpr QSize compactSize{1088, 660};
    explicit WebHost(QWidget *parent = nullptr);
    ~WebHost() override;
    void start(const QString &html);
    void send(const QJsonObject &object);

signals:
    void message(const QJsonObject &object);
    void failed(const QString &reason);

protected:
    bool event(QEvent *event) override;
#ifdef Q_OS_WIN
    bool eventFilter(QObject *object, QEvent *event) override;
#endif

private:
    // 普通消息保持 512 Ki 字符。HTTP 的 1 MiB 文本经过 JSON 转义后每字节最多占六个字符。
    static constexpr int maxHttpMessage = 7 * 1024 * 1024;
    static bool allowedSize(qsizetype units, const QJsonObject &object) {
        return units <= 512 * 1024 ||
               (units <= maxHttpMessage && object["type"] == "http" && object["action"] == "send");
    }
    class State;
    std::unique_ptr<State> state;
};
