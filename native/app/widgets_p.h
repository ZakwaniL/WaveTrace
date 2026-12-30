#pragma once
#include <QtWidgets>

// 工作台各页面共享的导航顺序和控件样式，页面序号与前端导航保持一致。
namespace WorkbenchUi {
enum Page { Projects, Terminal, Protocol, Analysis, Playback, Toolbox, Automation, Devices };

inline const QStringList names = {"本机配置", "调试", "协议", "分析", "回放", "工具箱", "测试", "连接设置"};
inline const QStringList designs = {"mist", "night"};
inline const QStringList modes = {"auto",   "text",       "template",     "justfloat",
                                  "binary", "modbus-rtu", "modbus-ascii", "modbus-tcp"};
inline const QStringList modeNames = {"自动解析",     "文本遥测",   "文本模板",     "JustFloat",
                                      "自定义二进制", "Modbus RTU", "Modbus ASCII", "Modbus TCP"};
inline const QList<QByteArray> tails = {"", "\r", "\n", "\r\n"};
inline const QList<QStringList> sections = {
    {},
    {},
    {"协议编辑", "CRC / LRC", "Modbus"},
    {"实时波形", "三维姿态", "频谱 FFT"},
    {},
    {"字节与位", "硬件计算", "点阵字库", "固件文件", "STM32 烧录", "总线分析", "ELF / MAP 分析", "RTT / SWO 日志"},
    {},
    {}};

QPushButton *button(QString title, QString style = {});
QComboBox *combo(QStringList entries);
QFrame *card();
QHBoxLayout *row(QBoxLayout *layout);
QString fmtTime(qint64 timestamp);
QString sizeText(double bytes);
void storeCombo(QComboBox *combo, const QString &label, const QVariant &data, int maximum);
} // namespace WorkbenchUi
