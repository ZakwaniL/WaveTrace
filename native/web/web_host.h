#pragma once

#include <QJsonObject>
#include <QWidget>
#include <memory>

// 仅承载应用内置文档。业务层与网页间只传递 JSON，不暴露任意脚本执行接口。
class WebHost final : public QWidget {
    Q_OBJECT
public:
    explicit WebHost(QWidget *parent = nullptr);
    ~WebHost() override;
    void start(const QString &html);
    void send(const QJsonObject &object);
    // 仅供本机自动化获取当前渲染结果。页面没有截图命令，也不能指定输出路径。
    void capturePreview();

signals:
    void message(const QJsonObject &object);
    void failed(const QString &reason);
    void previewReady(const QByteArray &png);

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    class State;
    std::unique_ptr<State> state;
};
