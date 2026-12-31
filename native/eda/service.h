#pragma once

#include <QCache>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <functional>
#include <memory>

class EdaMetadata;
class QTemporaryDir;

class QWidget;

// 每个窗口单独管理剪贴板监听、目录授权和任务，不接受网页传入的程序或绝对路径。
class EdaService final : public QObject {
    Q_OBJECT
public:
    EdaService(QWidget *window, bool temporary, QObject *parent);
    ~EdaService() override;
    void handle(const QJsonObject &request);
    void deactivate();
    static QJsonObject storedOptions();

signals:
    void message(const QJsonObject &event);

private:
    void respond(const QString &action, QJsonObject payload = {});
    void error(const QString &action, const QString &reason);
    void canceled(const QString &action);
    void setJob(const QString &action);
    void background(const QString &action, std::function<QJsonObject()> work, const QString &path = {});
    void save(const QJsonObject &request);
    void state();
    void restoreLibrary();
    void closeLibrary();
    void validateLibrary();
    void invalidateLibrary();
    void saveLibraryPreference();
    void watch(bool enable);
    void stopWatching();
    void chooseAppend();
    void setAppendTargets(const QJsonObject &data);
    void chooseAppendLibrary(int index);
    void finishAppend();
    bool chooseDirectory(const QString &action);
    QString libraryFile(const QString &relative) const;
    void writeList(const QJsonObject &request, bool index);

    void startEngine(const QString &action, const QJsonObject &request);
    void readOutput(bool last = false);
    void finishEngine(bool success);
    void abortEngine(const QString &reason);
    QString createOutput(const QString &parent, const QString &name);

    QWidget *const window;
    const bool temporary;
    QString output, lastOutput, cadenceRoot, libraryPath, job;
    QString selectedStep; // Granted by the native file picker for the current preview only.
    QJsonArray catalog;
    qsizetype librarySample = 0;
    QTimer libraryCheck;
    quint64 libraryEpoch = 0;
    bool libraryActive = false, rememberLibrary = false;
    EdaMetadata *metadata;
    QJsonArray appendCandidates;
    int appendIndex = -1;
    std::shared_ptr<QTemporaryDir> staged;
    QJsonObject appendRequest;
    QMetaObject::Connection clipboard;
    QProcess *process = nullptr;
    QTimer timeout;
    QByteArray pending, diagnostic;
    QString abortReason, currentOutput;
    QJsonObject result;
    // 仅在当前窗口保留最近导出的二维几何，不向用户的库目录写入预览文件。
    QCache<QString, QByteArray> exportedParts{12 * 1024 * 1024};
};
