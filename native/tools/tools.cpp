#include "common_p.h"
#include <QScrollArea>
#include <QStackedWidget>
#include <QTabWidget>

using namespace wt::tools_private;

namespace {
QScrollArea *scrolled(QWidget *page) {
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setWidget(page);
    return scroll;
}
} // namespace

ToolsPanel::ToolsPanel(QWidget *parent) : QWidget(parent), pages(new QStackedWidget) {
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(pages);
    pages->addWidget(scrolled(makeBytePage(this, updateBytes)));
    pages->addWidget(scrolled(makeCalcPage()));
    pages->addWidget(scrolled(makeGlyphPage(this)));
    pages->addWidget(scrolled(makeFirmwarePage()));
    auto *debug = new QTabWidget;
    debug->addTab(scrolled(makeFlashPage()), "STM32 烧录");
    debug->addTab(scrolled(makeSymbolPage()), "ELF / MAP 分析");
    debug->addTab(scrolled(makeTracePage()), "RTT / SWO 日志");
    pages->addWidget(debug);
    auto *bus = new QTabWidget;
    bus->addTab(scrolled(makeLogicPage()), "I²C / SPI 逻辑分析");
    bus->addTab(scrolled(makeDbcPage()), "CAN / DBC 解码");
    pages->addWidget(bus);
}

void ToolsPanel::setPage(int page) {
    if (page >= 0 && page < pages->count())
        pages->setCurrentIndex(page);
}

void ToolsPanel::inspectBytes(const QByteArray &data) {
    setPage(0);
    updateBytes(data);
}

bool toolsSelfTest(QString *error) {
    return testGlyph(error) && testBytes(error) && testFirmware(error) && testDebug(error) &&
           testLogic(error) && testDbc(error);
}
