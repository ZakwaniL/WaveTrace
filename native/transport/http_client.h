#pragma once

#include <QJsonObject>
#include <QObject>
#include <memory>

class HttpClient final : public QObject {
    Q_OBJECT
public:
    enum class FileSource { InlineData, NativePicker };
    explicit HttpClient(QObject *parent = nullptr, FileSource source = FileSource::InlineData);
    ~HttpClient() override;
    void handle(const QJsonObject &request);
    static QString validateCollectionItem(QJsonObject item);
    void download(const QJsonObject &request, const QString &pickedPath);
    // 仅传入原生文件选择框返回的路径。网页只获得本窗口有效的随机标识。
    QJsonObject selectFile(const QString &path, const QString &replaceId = {});
    void releaseFile(const QString &id);
    void releaseFiles();
    QJsonObject status() const;
    // 包含服务端返回的原文。只交给发起该请求的客户端，禁止写入项目或操作日志。
    QJsonObject lastResponse() const;

signals:
    void message(const QJsonObject &object);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
