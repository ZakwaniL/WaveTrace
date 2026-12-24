#include "protocol.h"
#include "checksum.h"
#include "modbus.h"

#include <QApplication>
#include <cmath>

using namespace WaveProtocol;

// 离线覆盖标准校验向量、三种 Modbus 封装、拆包与错误恢复及工程回填。
bool protocolSelfTest(QString *error) {
    auto fail = [error](const QString &s) {
        if (error)
            *error = "协议自检失败 · " + s;
        return false;
    };
    for (size_t i = 0; i < wt_crc_count; ++i) {
        auto &spec = wt_crc_catalog[i];
        if (wt_crc("123456789", 9, &spec) != spec.check)
            return fail(spec.name);
    }
    wt_crc_spec wide{"CRC-64/ECMA", 64, UINT64_C(0x42f0e1eba9ea3693), 0, 0, 0, 0, 0, 0};
    if (wt_crc("123456789", 9, &wide) != UINT64_C(0x6c40df5f0b497347))
        return fail("CRC-64");
    if (wt_lrc("123456789", 9) != 0x23)
        return fail("LRC");
    try {
        for (const auto &op : functions) {
            Bytes pdu = buildPdu(op, op.defaults, 0);
            for (int link : {RTU, ASCII, TCP}) {
                Bytes raw = wrap(pdu, link, 17, 99);
                auto m = decodeModbus(raw, link, 0, 1);
                if (m.pdu != pdu || m.unit != 17 || !m.frame.error.isEmpty())
                    return fail(op.title + " · " + m.frame.error);
            }
        }
    } catch (const QString &reason) {
        return fail(reason);
    }
    if (wrap(Bytes::fromHex("03006b0003"), RTU, 17, 0) != Bytes::fromHex("1103006b00037687"))
        return fail("RTU");
    if (wrap(Bytes::fromHex("0300000002"), ASCII, 1, 0) != ":010300000002FA\r\n")
        return fail("ASCII");
    if (wrap(Bytes::fromHex("0300000002"), TCP, 1, 7) != Bytes::fromHex("000700000006010300000002"))
        return fail("TCP");
    for (int link : {RTU, ASCII, TCP}) {
        Stream s;
        s.mode = mbModes.at(link);
        Bytes ok = wrap(Bytes::fromHex("0304000afff6"), link, 1, 7);
        Bytes ex = wrap(Bytes::fromHex("8302"), link, 1, 8);
        if (!s.feed(ok.left(3)).isEmpty())
            return fail("Modbus 拆包");
        const auto frames = s.feed(ok.mid(3) + ex + ok);
        if (frames.size() != 3 || frames[0].values.value("R1") != 65526 ||
            !frames[1].error.contains("非法地址") || frames[2].raw != ok)
            return fail("Modbus 连续响应与异常帧");
    }
    Stream sample;
    sample.mode = "power";
    Bytes broken = powerFrame;
    broken[8] = char(0xee);
    if (!sample.feed(powerFrame.left(4)).isEmpty())
        return fail("电源板拆包");
    auto output = sample.feed(powerFrame.mid(4) + broken + powerFrame);
    if (output.size() != 3 || output[0].values.value("Seq") != 43 ||
        std::abs(output[0].values.value("Voltage") - 2.78) > 1e-9 ||
        output[0].values.value("Undervoltage") != 1 || output[1].error.isEmpty() ||
        !output[1].values.isEmpty() || !output[2].error.isEmpty() || output[2].raw != powerFrame)
        return fail("电源板校验与恢复");
    output = sample.feed(Bytes::fromHex("ffaa55ff00") + powerFrame.left(4) + powerFrame);
    if (output.isEmpty() || output.last().raw != powerFrame || !output.last().error.isEmpty())
        return fail("截断恢复");
    sample.mode = "binary";
    sample.binary.sync = "WT";
    sample.binary.check = 0;
    sample.binary.lengthWidth = 0;
    sample.binary.fixed = 9;
    sample.binary.little = false;
    sample.binary.fields = {
        {"a", 2, "i16", 0.5, 1, ""}, {"b", 4, "f32", 1, 0, ""}, {"flag", 8, "bit6", 1, 0, ""}};
    output = sample.feed(Bytes::fromHex("5754fffc3fc0000040"));
    if (output.size() != 1 || output[0].values.value("a") != -1 || output[0].values.value("b") != 1.5 ||
        output[0].values.value("flag") != 1)
        return fail("定长大端与位字段");
    sample.mode = "auto";
    Bytes jf = Bytes::fromHex("0000803f000020400000807f");
    output = sample.feed("ax=-0.9,ay=1.7\n1,2\n{\"gyro\":3.5}\r\n" + jf);
    if (output.size() != 4 || output[0].values.value("ax") != -0.9 || output[1].values.value("CH2") != 2 ||
        output[2].values.value("gyro") != 3.5 || output[3].values.value("CH2") != 2.5)
        return fail("文本、JSON 与 JustFloat");
    sample.mode = "template";
    if (!sample.tmpl.compile("A:{A} B:{B}") || sample.feed("A:15 B:16\n").value(0).values.value("B") != 16)
        return fail("模板");
    if (qobject_cast<QApplication *>(QCoreApplication::instance())) {
        ProtocolPanel panel;
        bool sent = false;
        QObject::connect(&panel, &ProtocolPanel::sendRequested, [&sent] { sent = true; });
        panel.setMode("binary");
        auto obj = panel.settings();
        panel.setMode("text");
        panel.setSettings(obj);
        if (panel.mode() != "binary" || panel.feed(powerFrame).value(0).values.value("Seq") != 43 || sent)
            return fail("工程设置恢复");
    }
    return true;
}
