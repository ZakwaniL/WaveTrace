#pragma once

#include <QHash>
#include <QJsonObject>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QSet>

class QAbstractItemView;
class QLayout;
class QTextDocument;
class QWidget;

// 仅在 Qt 界面线程访问。一次 begin / end 可以组合多个根节点，动作仅对本轮呈现的控件有效。
class FormModel final {
public:
    FormModel() = default;
    FormModel(const FormModel &) = delete;
    FormModel &operator=(const FormModel &) = delete;

    void begin();
    QJsonObject describe(QWidget *root);
    void end();
    QWidget *lookup(int id) const;
    bool apply(const QJsonObject &action);
    void reset();

private:
    struct Entry {
        QPointer<QWidget> widget, root;
        // 内嵌控件有时在表格换行后才 deleteLater，必须再核对它仍属原单元格。
        QPointer<QAbstractItemView> table;
        QPersistentModelIndex cell;
        int start = 0, count = 0, total = 0, lastRow = -1, revision = -1;
    };

    int identify(QWidget *widget, QWidget *root);
    QJsonObject node(QWidget *widget, QWidget *root);
    QJsonObject layout(QLayout *layout, QWidget *root);
    QJsonObject collection(QAbstractItemView *view, int id, QWidget *root);
    static bool changeCell(QAbstractItemView *view, const Entry &entry, const QJsonObject &action);
    static QJsonObject area(QTextDocument *document, const QString &placeholder, bool readOnly, Entry &entry);
    static bool changeArea(QTextDocument *document, const Entry &entry, const QJsonObject &action);

    QHash<QWidget *, int> ids;
    QHash<int, Entry> entries;
    QSet<int> exposed;
    int nextId = 1;
    bool building = false;
};
