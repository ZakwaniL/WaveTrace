#include "session/session.h"
#include "release.h"

bool sessionSelfTest(QString *err) {
    QTemporaryDir tmp;
    auto fail = [&](const QString &s) {
        *err = "session: " + s;
        return false;
    };
    if (!tmp.isValid())
        return fail("temporary directory");
    for (QString suffix : {"wtr", "csv", "bin"}) {
        QString path = tmp.filePath("trace." + suffix);
        Recorder r;
        if (!r.start(path, {{"ok", true}}).isEmpty())
            return fail("open");
        for (int i = 0; i < 5000; i++)
            if (!r.append({1000 + i / 2, i % 2 ? "TX" : "RX", QByteArray::fromHex("ff0011"), "test"}))
                return fail("queue");
        if (!r.finish().isEmpty())
            return fail("write");
        QVector<Event> events;
        QJsonObject cfg;
        QString error;
        if (!loadCapture(path, events, cfg, error))
            return fail(error);
        if (suffix == "bin") {
            if (QFileInfo(path).size() != 7500)
                return fail("RX only");
        } else if (events.size() != 5000 || events[1].time != 1000 || events.last().dir != "TX" ||
                   events[2].data != QByteArray::fromHex("ff0011"))
            return fail("roundtrip");
        if (suffix == "wtr") {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly) ||
                QJsonDocument::fromJson(file.readLine()).object()["format"] !=
                    WaveTraceRelease::recordingFormat)
                return fail("WTR format");
            if (!cfg["ok"].toBool())
                return fail("snapshot");
        }
    }
    // 后续事件故意使用有效数据，确保失败确实来自第一行的格式检查。
    const auto path = tmp.filePath("header.WTR");
    const QByteArray event = "{\"t\":1000,\"dir\":\"RX\",\"data\":\"AQI=\"}\n";
    const QByteArray csv = "unix_ms,direction,bytes,hex\r\n1000,RX,2,01 02\r\n";
    const QList<QByteArray> invalid{{},
                                    "\n" + event,
                                    event + event,
                                    "{}\n" + event,
                                    "{\"format\":\"obsolete\"}\n" + event,
                                    "{\"format\":1}\n" + event,
                                    QByteArray(R"({"format":"WaveTrace-1.0.0"})") + '\n' + event,
                                    QByteArray(R"({"format":"WaveTrace-1.1.0"})") + '\n' + event,
                                    QByteArray(R"({"format":"WaveTrace-1.1.1"})") + '\n' + event,
                                    QByteArray(R"({"format":"WaveTrace-99.0.0"})") + '\n' + event,
                                    csv};
    QString error;
    QVector<Event> events;
    QJsonObject cfg;
    for (const auto &input : invalid) {
        if (!atomicWrite(path, input, error))
            return fail(error);
        events = {{1, "TX", "old", {}}};
        cfg = {{"old", true}};
        if (loadCapture(path, events, cfg, error) || !error.contains(WaveTraceRelease::recordingFormat) ||
            !events.isEmpty() || !cfg.isEmpty())
            return fail("WTR header validation");
    }
    const auto header = QJsonDocument(QJsonObject{{"format", WaveTraceRelease::recordingFormat}})
                            .toJson(QJsonDocument::Compact);
    if (!atomicWrite(path, "\xef\xbb\xbf" + header + "\r\n" + event, error) ||
        !loadCapture(path, events, cfg, error) || events.size() != 1 ||
        events.first().data != QByteArray::fromHex("0102"))
        return fail("UTF-8 BOM and CRLF");
    const auto csvPath = tmp.filePath("rx.CSV");
    if (!atomicWrite(csvPath, "\xef\xbb\xbf" + csv, error) || !loadCapture(csvPath, events, cfg, error) ||
        events.size() != 1 || events.first().time != 1000 ||
        events.first().data != QByteArray::fromHex("0102"))
        return fail("CSV header");
    QByteArray b;
    if (parseBytes("0fe", "HEX", "", b) || parseBytes("256", "DEC", "", b) ||
        !parseBytes("0xAA 55", "HEX", "", b) || b != QByteArray::fromHex("aa55"))
        return fail("input");
    for (QString enc : {"GBK", "GB18030", "UTF-8"})
        if (decodeText(encodeText("波迹", enc), enc) != "波迹")
            return fail(enc);
    return true;
}
