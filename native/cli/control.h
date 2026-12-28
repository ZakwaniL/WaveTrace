#pragma once
#include "ipc.h"
#include <QHash>

class Workbench;
class SessionBridge;

// 每个窗口独立处理本机请求。网页只能完成本窗口发出的查询，不能调用 CLI 操作。
class LocalControl final : public QObject {
  public:
    LocalControl(Workbench *window, SessionBridge *bridge);
    void fromView(const QJsonObject &message);

  private:
    struct Query {
        QString command, tool;
        WtCli::Reply reply;
    };
    void access(const QString &mode);
    void request(const QJsonObject &input, WtCli::Reply reply);
    void query(const QString &command, const QString &tool, WtCli::Reply reply);
    QJsonObject status() const;
    QJsonObject settings(const QString &tool, const QJsonObject &ui) const;
    QJsonObject messages(int limit, bool payload) const;
    QJsonObject action(const QJsonObject &input, bool shareUrls);
    QJsonObject brokerState() const;

    Workbench *window;
    SessionBridge *bridge;
    WtCli::Server *server = nullptr;
    QString accessMode = "off";
    QHash<QString, Query> pending;
    bool isolated;
};
