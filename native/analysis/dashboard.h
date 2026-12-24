#pragma once

#include "analysis_common.h"

#include <QJsonObject>
#include <vector>

class QGridLayout;
class QScrollArea;

namespace wavetrace::analysis {
struct Meter;

struct TileConfig {
    QString key, title, unit, command;
    int kind = 0, alarmMode = 0;
    double low = 0, high = 5, threshold = 3;
    bool active = false, hex = false, crlf = true;
    bool exceeded(double v) const;
    QJsonObject json() const;
    void read(const QJsonObject &o);
    QByteArray bytes(double level) const;
};

struct Dashboard : QWidget {
    History *live;
    bool automatic = true;
    std::vector<TileConfig> configs;
    std::vector<Meter *> meters;
    QGridLayout *gridLayout;
    QScrollArea *area;
    int columns = 3;
    std::function<void(const QByteArray &)> send;
    std::function<void(quint64, const QString &)> notify;
    explicit Dashboard(History *h);
    void edit(int i);
    void popup(int i, QPushButton *anchor);
    void rebuild();
    void sync();
    void refresh();
    void check(quint64 id, const QMap<QString, double> &values);
};
} // namespace wavetrace::analysis
