#include "widgets_p.h"

namespace WorkbenchUi {
QPushButton *button(QString t, QString style) {
    auto b = new QPushButton(t);
    b->setCursor(Qt::PointingHandCursor);
    b->setObjectName(style);
    return b;
}
QComboBox *combo(QStringList l) {
    auto c = new QComboBox;
    c->addItems(l);
    return c;
}
QFrame *card() {
    auto w = new QFrame;
    w->setObjectName("card");
    return w;
}
QHBoxLayout *row(QBoxLayout *l) {
    auto r = new QHBoxLayout;
    r->setSpacing(7);
    l->addLayout(r);
    return r;
}
QString fmtTime(qint64 ms) {
    return QDateTime::fromMSecsSinceEpoch(ms).toString("HH:mm:ss.zzz");
}
QString sizeText(double n) {
    return n < 1024      ? QString::number(qint64(n)) + " B"
           : n < 1048576 ? QString::number(n / 1024, 'f', 1) + " KB"
                         : QString::number(n / 1048576, 'f', 2) + " MB";
}
void storeCombo(QComboBox *c, const QString &label, const QVariant &data, int maximum) {
    int n = c->findText(label);
    if (n >= 0)
        c->removeItem(n);
    c->insertItem(0, label, data);
    if (c->count() > maximum)
        c->removeItem(maximum);
    c->setCurrentIndex(0);
}

} // namespace WorkbenchUi
