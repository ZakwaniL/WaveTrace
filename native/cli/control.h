#pragma once
#include "ipc.h"
#include <QHash>
#include <QJsonArray>

class Workbench;
class SessionBridge;
class HttpClient;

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
    void query(const QString &command, const QString &tool, WtCli::Reply reply, const QJsonObject &params = {});
    void beginHttp(const QJsonObject &input, WtCli::Reply reply);
    void sendHttp(const QJsonObject &request);
    void runHttpScript(const QString &stage);
    void httpScriptResult(const QJsonObject &message);
    void finishHttp(const QString &error = {});
    QJsonObject status() const;
    QJsonObject settings(const QString &tool, const QJsonObject &ui) const;
    QJsonObject messages(int limit, bool payload) const;
    QJsonObject action(const QJsonObject &input, bool shareUrls);
    QJsonObject brokerState() const;

    Workbench *window;
    SessionBridge *bridge;
    WtCli::Server *server = nullptr;
    struct HttpTask {
        HttpClient *client = nullptr;
        WtCli::Reply reply;
        bool scripts = false;
        QString id, stage, testScript;
        QJsonObject request, context;
        QJsonValue collectionRow;
        QJsonArray tests;
    } http;
    QString accessMode = "off";
    QHash<QString, Query> pending;
    bool isolated;
};
