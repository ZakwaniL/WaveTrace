#include "session.h"
#include <QColor>

QString EventModel::display(const Event &e) const {
    if (mode == "HEX")
        return hexBytes(e.data);
    if (mode == "DEC") {
        QStringList s;
        for (uchar c : e.data)
            s << QString::number(c);
        return s.join(' ');
    }
    return decodeText(e.data, encoding);
}
QVariant EventModel::headerData(int n, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole)
        return {};
    return QStringList{"时间", "方向", "数据", "详情"}.value(n);
}
QVariant EventModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= list.size())
        return {};
    auto &e = list.at(index.row());
    if (role == Qt::ForegroundRole) {
        if (index.column() == 1)
            return QColor(e.dir == "TX" ? "#84acff" : e.dir == "RX" ? "#49ddc3" : "#ffc477");
        if (index.column() == 0)
            return QColor("#9ab2d3");
        if (index.column() == 3)
            return QColor("#a5c7f1");
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole)
        return {};
    if (index.column() == 0)
        return QDateTime::fromMSecsSinceEpoch(e.time).toString("HH:mm:ss.zzz");
    if (index.column() == 1)
        return e.dir;
    if (index.column() == 3)
        return e.note;
    if (e.data.size() > 1024) {
        auto copy = e;
        copy.data.truncate(1024);
        return display(copy) + " …";
    }
    return display(e).replace('\r', "").replace('\n', " ↵ ");
}
void EventModel::append(const QVector<Event> &batch) {
    if (batch.isEmpty())
        return;
    constexpr int max = 4000;
    if (batch.size() >= max) {
        reset(batch.last(max));
        return;
    }
    int n = list.size() + batch.size() - max;
    if (n > 0) {
        beginRemoveRows({}, 0, n - 1);
        list.remove(0, n);
        endRemoveRows();
    }
    beginInsertRows({}, list.size(), list.size() + batch.size() - 1);
    list += batch;
    endInsertRows();
}
void EventModel::reset(const QVector<Event> &v) {
    beginResetModel();
    list = v;
    endResetModel();
}
