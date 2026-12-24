#include "session.h"
#ifdef Q_OS_WIN
#include <windows.h>
#endif

QString hexBytes(const QByteArray &b) {
    return QString::fromLatin1(b.toHex(' ').toUpper());
}
QByteArray encodeText(const QString &s, const QString &enc, bool *ok) {
    if (ok)
        *ok = true;
    if (enc == "UTF-8")
        return s.toUtf8();
    if (enc == "ASCII") {
        for (auto ch : s)
            if (ch.unicode() > 127) {
                if (ok)
                    *ok = false;
                return {};
            }
        return s.toLatin1();
    }
#ifdef Q_OS_WIN
    auto page = enc == "GB18030" ? 54936 : 936;
    const auto text = reinterpret_cast<const wchar_t *>(s.utf16());
    int n = WideCharToMultiByte(page, 0, text, s.size(), nullptr, 0, nullptr, nullptr);
    QByteArray data(n, 0);
    if (n)
        WideCharToMultiByte(page, 0, text, s.size(), data.data(), n, nullptr, nullptr);
    if (ok)
        *ok = decodeText(data, enc) == s;
    return data;
#else
    QStringEncoder encoder(enc.toLatin1().constData());
    if (encoder.isValid())
        return encoder.encode(s);
    if (ok)
        *ok = false;
    return {};
#endif
}
QString decodeText(const QByteArray &b, const QString &enc) {
    if (enc == "UTF-8")
        return QString::fromUtf8(b);
    if (enc == "ASCII")
        return QString::fromLatin1(b);
#ifdef Q_OS_WIN
    auto page = enc == "GB18030" ? 54936 : 936;
    int n = MultiByteToWideChar(page, 0, b.constData(), b.size(), nullptr, 0);
    QString s(n, Qt::Uninitialized);
    if (n)
        MultiByteToWideChar(page, 0, b.constData(), b.size(), reinterpret_cast<wchar_t *>(s.data()), n);
    return s;
#else
    QStringDecoder decoder(enc.toLatin1().constData());
    if (decoder.isValid())
        return decoder.decode(b);
    return QString::fromUtf8(b);
#endif
}
bool parseBytes(const QString &text, const QString &mode, const QString &enc, QByteArray &out) {
    out.clear();
    if (mode == "HEX") {
        QString v = text;
        v.remove(QRegularExpression("0[xX]")).remove(QRegularExpression("[\\s,，]+"));
        if (v.isEmpty() || v.size() % 2 || v.contains(QRegularExpression("[^a-fA-F0-9]")))
            return false;
        out = QByteArray::fromHex(v.toLatin1());
    } else if (mode == "DEC") {
        for (auto s : text.split(QRegularExpression("[\\s,，]+"), Qt::SkipEmptyParts)) {
            bool ok;
            int n = s.toInt(&ok);
            if (!ok || n < 0 || n > 255) {
                out.clear();
                return false;
            }
            out += char(n);
        }
    } else {
        bool ok;
        out = encodeText(text, enc, &ok);
        if (!ok)
            return false;
    }
    return !out.isEmpty();
}
