#pragma once

#include <QJsonArray>
#include <QJsonObject>

// 与窗口和网络无关，可在后台线程导入 BOM、扫描库和写出文件。
namespace EdaLibrary {
QJsonObject parseText(const QString &text);
QJsonObject importList(const QString &path);
QJsonObject exportList(const QString &path, const QJsonArray &items);
QJsonObject scan(const QString &directory);
QJsonObject exportIndex(const QString &path, const QJsonArray &items);
} // namespace EdaLibrary
