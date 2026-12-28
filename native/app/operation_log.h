#pragma once

#include <QJsonObject>
#include <QString>

// 由工作台线程调用。只传递固定事件名和白名单字段，禁止传入原始请求、报文或异常文本。
namespace OperationLog {
void start(const QString &directory);
bool needsChoice();
bool enabled();
bool setEnabled(bool enabled);
bool available();
void record(const QString &event, const QJsonObject &fields = {});
void finish();
QString directory();
bool exportTo(const QString &path);
} // namespace OperationLog
