#pragma once

#include "tools.h"
#include <QComboBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

// 仅供工具箱内部实现使用。页面通过工厂接入，主窗口不依赖具体控件类型。
namespace wt::tools_private {
QComboBox *choices(QStringList list);
QSpinBox *integer(int low, int high, int value);
QPushButton *action(QString name, std::function<void()> fn);
QHBoxLayout *line(std::initializer_list<QWidget *> widgets, bool stretch = false);
QPlainTextEdit *terminal(bool readOnly = true);
QLabel *hint(const QString &text);
void warn(QWidget *w, const QString &error);
bool writeFile(QWidget *w, const QString &name, const QByteArray &data);
QString hx(quint64 v, int digits = 2);
QString describe(double v);
quint16 rgb565(QRgb p);

// 点阵输入、代码导出和字节查看器必须使用相同的字节顺序及分隔符规则。
QByteArray parseBytes(QString text, int base = 16);
QString formatted(const QByteArray &data, int format, int columns = 16);
QHBoxLayout *pathLine(QWidget *widget, QString label, QLineEdit *edit, QString filter);

QWidget *makeBytePage(ToolsPanel *owner, std::function<void(const QByteArray &)> &replace);
QWidget *makeCalcPage();
QWidget *makeGlyphPage(ToolsPanel *owner);
QWidget *makeFirmwarePage();
QWidget *makeFlashPage();
QWidget *makeSymbolPage();
QWidget *makeTracePage();
QWidget *makeLogicPage();
QWidget *makeDbcPage();

// 内部用例只使用内置样本，不启动烧录器或连接设备。
bool testBytes(QString *error);
bool testGlyph(QString *error);
bool testFirmware(QString *error);
bool testDebug(QString *error);
bool testLogic(QString *error);
bool testDbc(QString *error);
} // namespace wt::tools_private
