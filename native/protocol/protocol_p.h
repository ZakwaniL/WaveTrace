#pragma once

#include "protocol.h"
#include "modbus.h"

#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace WaveProtocol {
extern const QStringList checksumLabels;
extern const QStringList types;

QComboBox *combo(const QStringList &items);
QSpinBox *spin(int lo, int hi, int initial);
QLabel *note(const QString &text);
QHBoxLayout *row(QVBoxLayout *layout);
void labeled(QHBoxLayout *layout, const QString &label, QWidget *control, int stretch = 0);
QPushButton *action(QBoxLayout *layout, const QString &label, bool primary = false);
QTableWidget *table(const QStringList &labels);
void cell(QTableWidget *t, int i, int j, const QString &text, bool editable = false);
QPlainTextEdit *output();
} // namespace WaveProtocol

// 三个工具页共享同一协议选择与会话，控件由 Qt 父子关系管理。
struct ProtocolPanel::Impl {
    ProtocolPanel *q;
    QStackedWidget *pages = new QStackedWidget;
    QComboBox *selection =
        WaveProtocol::combo({"自动识别", "文本 / CSV / JSON", "文本模板", "JustFloat", "自定义二进制",
                             "电源监测板", "Modbus RTU", "Modbus ASCII", "Modbus TCP"});
    QLineEdit *pattern = new QLineEdit("A:{A} B:{B}"), *sync = new QLineEdit("AA 55");
    QComboBox *order = WaveProtocol::combo({"小端 LE", "大端 BE"});
    QComboBox *lengthType = WaveProtocol::combo({"定长", "长度 u8", "长度 u16"});
    QComboBox *check = WaveProtocol::combo(WaveProtocol::checksumLabels);
    QSpinBox *lengthAt = WaveProtocol::spin(0, 8191, 2), *fixed = WaveProtocol::spin(1, 8192, 9);
    QSpinBox *extra = WaveProtocol::spin(-8191, 8192, 5), *checkAt = WaveProtocol::spin(0, 8191, 0);
    QWidget *binaryPane = new QWidget, *templatePane = new QWidget;
    QLabel *helper = WaveProtocol::note(""), *fieldHint = WaveProtocol::note("");
    QTableWidget *fields =
        WaveProtocol::table({"字段", "起点", "类型", "倍率", "偏移量", "单位", "字节", "解析值"});
    QLineEdit *sample = new QLineEdit;
    QComboBox *sampleType = WaveProtocol::combo({"HEX", "UTF-8"});
    QPlainTextEdit *preview = WaveProtocol::output();
    WaveProtocol::Stream stream;
    // 批量回填控件时暂停重新编译，避免用半更新的规则解析新数据。
    bool loading = false;
    WaveProtocol::Bytes sampleBytes;

    // 校验计算器的输入和结果与流式接收缓冲相互独立。
    QComboBox *preset = new QComboBox, *crcInputMode = WaveProtocol::combo({"HEX", "UTF-8"}),
              *crcOrder = WaveProtocol::combo({"高字节在前", "低字节在前"});
    QSpinBox *width = WaveProtocol::spin(8, 64, 16);
    QLineEdit *poly = new QLineEdit, *initial = new QLineEdit, *xorOut = new QLineEdit;
    QCheckBox *refin = new QCheckBox("输入反转"), *refout = new QCheckBox("输出反转");
    QPlainTextEdit *crcInput = new QPlainTextEdit, *crcOutput = WaveProtocol::output();
    QLabel *crcResult = WaveProtocol::note("");
    WaveProtocol::Bytes crcMessage;

    // 一个会话最多挂起一个 Modbus 请求。waiting 记录已发送的 PDU，
    // 后续编辑请求参数不得改变当前等待的响应匹配条件。
    QComboBox *link = WaveProtocol::combo({"RTU", "ASCII", "TCP"}), *function = new QComboBox,
              *base = WaveProtocol::combo({"从 0 起", "从 1 起"});
    QSpinBox *unit = WaveProtocol::spin(0, 255, 1), *tid = WaveProtocol::spin(0, 65535, 1);
    QSpinBox *period = WaveProtocol::spin(100, 60000, 1000), *timeout = WaveProtocol::spin(100, 60000, 1000);
    QGridLayout *params = new QGridLayout;
    QVector<QLineEdit *> inputs;
    QLineEdit *request = new QLineEdit, *inspect = new QLineEdit;
    QComboBox *direction = WaveProtocol::combo({"自动", "请求", "响应"}),
              *regOrder = WaveProtocol::combo({"ABCD", "BADC", "CDAB", "DCBA"});
    QPlainTextEdit *info = WaveProtocol::output();
    QTableWidget *registers = WaveProtocol::table({"地址", "HEX", "无符号", "有符号", "Float32", "变化"});
    QLabel *status = WaveProtocol::note(""), *mbHint = WaveProtocol::note("");
    QPushButton *poll = nullptr, *once = nullptr, *prepare = nullptr;
    QTimer *pollTimer, *deadline;
    QElapsedTimer elapsed;
    WaveProtocol::Bytes outgoing, pdu, waiting;
    int waitUnit = 0, waitTid = 0, waitLink = 0, startAddress = 0;
    int sent = 0, good = 0, bad = 0, expired = 0;
    QVector<int> lastValues;
    bool updating = false;

    explicit Impl(ProtocolPanel *owner);
    void init();
    QVBoxLayout *page();

    void setupEditor();
    void chooseMode(bool notify = true);
    void addField(const QStringList &values);
    void compile(bool notify = true);
    void showSample();
    void showField(int index);
    void setupCrc();
    void calculate();
    void setupModbus();
    void resetParams();
    void build();
    void showPacket(const WaveProtocol::ModbusPacket &m);
    void showRegisters(const QVector<int> &values);
    void send();
    void updateStats(const QString &message);
    void accept(DecodedFrame &item);
    QJsonObject save() const;
    void restore(const QJsonObject &obj);
};
