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
    class State;
    std::unique_ptr<State> state;
};
