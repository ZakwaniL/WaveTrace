#include "metadata.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

EdaMetadata::EdaMetadata(QObject *parent) : QObject(parent) {
    timeout.setInterval(45000);
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] { finishBatch(false); });
}

EdaMetadata::~EdaMetadata() { stop(); }

void EdaMetadata::rememberProduct(const QString &id, const QString &key) {
    static const QRegularExpression validKey(R"(\A[1-9][0-9]{0,13}\z)");
    if (!validKey.match(key).hasMatch()) return;
    if (productIds.size() >= 2048 && !productIds.contains(id))
        productIds.erase(productIds.begin());
    productIds.insert(id, key);
}

void EdaMetadata::enqueue(const QJsonArray &ids) {
    static const QRegularExpression valid(R"(\AC[1-9][0-9]{0,9}\z)");
    QJsonArray overflow;
    for (const auto &value : ids) {
        const auto id = value.toString().toUpper();
        if (!valid.match(id).hasMatch() || pending.contains(id)) continue;
        if (pending.size() >= 1000) {
            overflow.append(id);
            continue;
        }
        pending.insert(id);
        queue.enqueue(id);
    }
    if (!overflow.isEmpty()) report({}, overflow);
    startBatch();
}

void EdaMetadata::startBatch() {
    if (worker || queue.isEmpty()) return;
    QJsonArray ids;
    while (!queue.isEmpty() && ids.size() < 64) {
        const auto id = queue.dequeue();
        ids.append(id);
        active.insert(id);
    }
    complete = false;
    worker = new QProcess(this);
    worker->setProgram(QCoreApplication::applicationFilePath());
    worker->setArguments({"--eda-worker"});
    worker->setWorkingDirectory(QCoreApplication::applicationDirPath());
    worker->setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    worker->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    connect(worker, &QProcess::started, this, [this, ids] {
        const QJsonObject request{{"action", "metadata"}, {"ids", ids}};
        worker->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
        worker->closeWriteChannel();
    });
    connect(worker, &QProcess::readyReadStandardOutput, this, &EdaMetadata::readOutput);
    connect(worker, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finishBatch(false);
    });
    connect(worker, &QProcess::finished, this, [this, current = worker](int code, QProcess::ExitStatus status) {
        readOutput();
        if (worker == current) finishBatch(complete && code == 0 && status == QProcess::NormalExit);
    });
    timeout.start();
    worker->start();
}

void EdaMetadata::readOutput() {
    if (!worker) return;
    buffer += worker->readAllStandardOutput();
    QJsonArray items, failed;
    while (!buffer.isEmpty()) {
        const auto newline = buffer.indexOf('\n');
        if (newline < 0) break;
        const auto event = QJsonDocument::fromJson(buffer.left(newline)).object();
        buffer.remove(0, newline + 1);
        if (event["type"] == "result") {
            complete = event["ok"].toBool();
            continue;
        }
        const auto id = event["id"].toString();
        if (event["type"] != "metadata" || !active.remove(id)) continue;
        pending.remove(id);
        timeout.start();
        const auto item = event["item"].toObject();
        if (item["id"] == id) {
            rememberProduct(id, item["productId"].toString());
            items.append(item);
        } else failed.append(id);
    }
    if (buffer.size() > 32 * 1024) {
        finishBatch(false);
    }
    report(items, failed);
}

void EdaMetadata::report(const QJsonArray &items, const QJsonArray &failed) {
    if (items.isEmpty() && failed.isEmpty()) return;
    emit message({{"type", "eda"}, {"action", "metadata"}, {"ok", true},
                  {"items", items}, {"failedIds", failed}});
}

void EdaMetadata::finishBatch(bool healthy) {
    // On timeout, crash or prolonged loss of connectivity, offer a manual retry
    // for all outstanding IDs instead of repeatedly launching failing batches.
    QJsonArray failed;
    if (!healthy) {
        failed = QJsonArray::fromStringList(pending.values());
        stop();
    } else {
        for (const auto &id : std::as_const(active)) {
            pending.remove(id);
            failed.append(id);
        }
        releaseWorker();
        startBatch();
    }
    report({}, failed);
}

void EdaMetadata::releaseWorker() {
    timeout.stop();
    buffer.clear();
    active.clear();
    auto *old = std::exchange(worker, nullptr);
    if (!old) return;
    old->disconnect(this);
    if (old->state() == QProcess::NotRunning) old->deleteLater();
    else {
        connect(old, &QProcess::finished, old, &QObject::deleteLater);
        old->kill();
    }
}

void EdaMetadata::stop() {
    queue.clear();
    pending.clear();
    releaseWorker();
}
