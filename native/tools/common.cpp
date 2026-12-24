#include "common_p.h"
#include "web/web_dialog.h"
#include <QRegularExpression>
#include <QSaveFile>

namespace wt::tools_private {
QComboBox *choices(QStringList list) {
    auto *cb = new QComboBox;
    cb->addItems(list);
    return cb;
}
QSpinBox *integer(int low, int high, int value) {
    auto *s = new QSpinBox;
    s->setRange(low, high);
    s->setValue(value);
    return s;
}
QPushButton *action(QString name, std::function<void()> fn) {
    auto *button = new QPushButton(name);
    QObject::connect(button, &QPushButton::clicked, button, [fn](bool) { fn(); });
    return button;
}
QHBoxLayout *line(std::initializer_list<QWidget *> widgets, bool stretch) {
    auto *row = new QHBoxLayout;
    row->setSpacing(6);
    for (auto *widget : widgets)
        row->addWidget(widget);
    if (stretch)
        row->addStretch();
    return row;
}
QPlainTextEdit *terminal(bool readOnly) {
    auto *e = new QPlainTextEdit;
    e->setReadOnly(readOnly);
    e->setFont(QFont("Consolas", 10));
    e->setMinimumHeight(78);
    return e;
}
QLabel *hint(const QString &text) {
    auto *l = new QLabel(text);
    l->setWordWrap(true);
    l->setTextFormat(Qt::PlainText);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}
void warn(QWidget *w, const QString &error) {
    WebDialog::warning(w, "WaveTrace", error);
}
bool writeFile(QWidget *w, const QString &name, const QByteArray &data) {
    if (name.isEmpty())
        return false;
    QSaveFile f(name);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        warn(w, f.errorString());
        return false;
    }
    return true;
}
QString hx(quint64 v, int digits) {
    return QString::number(v, 16).toUpper().rightJustified(digits, '0');
}
QString describe(double v) {
    return QString::number(v, 'g', 10);
}

// DB 也是合法的 HEX 字节。仅当首个操作数带 H 后缀时才移除汇编指令。
QByteArray parseBytes(QString text, int base) {
    text.replace(QRegularExpression(R"(/\*[\s\S]*?\*/|//[^\n]*|;[^\n]*)"), " ");
    if (text.contains('='))
        text = text.mid(text.indexOf('=') + 1);
    text.replace(QRegularExpression(R"((?im)^[ \t]*DB[ \t]+(?=[0-9a-f]{1,3}H\b))"), "");
    const auto tokens = text.split(QRegularExpression(R"([,\s{}]+)"), Qt::SkipEmptyParts);
    QByteArray data;
    for (QString s : tokens) {
        bool ok = false;
        if (base == 16) {
            if (s.startsWith("0x", Qt::CaseInsensitive))
                s.remove(0, 2);
            if (s.endsWith('H', Qt::CaseInsensitive)) {
                s.chop(1);
                if (s.size() == 3 && s.front() == '0')
                    s.remove(0, 1);
            }
            static const QRegularExpression hex("^[0-9a-fA-F]+$");
            if (!hex.match(s).hasMatch() || s.size() % 2)
                return {};
            data += QByteArray::fromHex(s.toLatin1());
        } else {
            if (base == 2 && s.startsWith("0b", Qt::CaseInsensitive))
                s.remove(0, 2);
            uint n = s.toUInt(&ok, base);
            if (!ok || n > 255 || (base == 2 && s.size() > 8))
                return {};
            data.append(char(n));
        }
    }
    return data;
}
QString formatted(const QByteArray &data, int format, int columns) {
    QStringList lines;
    if (format == 0)
        lines << "static const unsigned char bitmap[] = {";
    for (qsizetype i = 0; i < data.size(); i += columns) {
        QStringList parts;
        for (qsizetype j = i; j < qMin<qsizetype>(data.size(), i + columns); j++) {
            auto b = quint8(data[j]);
            if (format <= 1)
                parts << ("0x" + hx(b));
            if (format == 2)
                parts << ((b >= 160 ? "0" : "") + hx(b) + "H");
            if (format == 3)
                parts << hx(b);
            if (format == 4)
                parts << QString::number(b);
        }
        switch (format) {
        case 0:
            lines << ("    " + parts.join(", ") + ",");
            break;
        case 1:
            lines << ("{" + parts.join(", ") + "},");
            break;
        case 2:
            lines << ("DB " + parts.join(", "));
            break;
        default:
            lines << parts.join(" ");
        }
    }
    if (format == 0)
        lines << "};";
    return lines.join('\n');
}

quint16 rgb565(QRgb p) {
    return quint16(((qRed(p) >> 3) << 11) | ((qGreen(p) >> 2) << 5) | (qBlue(p) >> 3));
}

QHBoxLayout *pathLine(QWidget *widget, QString label, QLineEdit *edit, QString filter) {
    // 可执行文件与设备输入文件只能通过系统文件选择器指定。
    edit->setProperty("webFileField", true);
    edit->setReadOnly(true);
    edit->setPlaceholderText("请选择文件");
    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(label));
    row->addWidget(edit, 1);
    row->addWidget(action("浏览…", [=] {
        const QString path = QFileDialog::getOpenFileName(widget->window(), "选择" + label, {}, filter);
        if (!path.isEmpty())
            edit->setText(path);
    }));
    return row;
}
} // namespace wt::tools_private
