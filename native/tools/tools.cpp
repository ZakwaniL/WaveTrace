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
    connect(this, &ToolsPanel::traceData, this, [this](quint16 port, const QByteArray &) {
        connectedTracePort = port;
    });
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(pages);
    pages->addWidget(scrolled(makeBytePage(this, updateBytes)));
    pages->addWidget(scrolled(makeCalcPage()));
    pages->addWidget(scrolled(makeGlyphPage(this)));
    pages->addWidget(scrolled(makeFirmwarePage()));
    pages->addWidget(scrolled(makeFlashPage()));
    auto *bus = new QTabWidget;
    bus->addTab(scrolled(makeLogicPage()), "UART / I²C / SPI 逻辑分析");
    bus->addTab(scrolled(makeDbcPage()), "CAN / DBC 解码");
    pages->addWidget(bus);
    // 已固定的烧录和总线工具沿用原编号。静态分析与实时日志各自保留输入。
    pages->addWidget(scrolled(makeSymbolPage()));
    pages->addWidget(scrolled(makeTracePage(this)));
}

void ToolsPanel::setPage(int page) {
    if (page >= 0 && page < pages->count())
        pages->setCurrentIndex(page);
}

bool ToolsPanel::selectSubpage(int page, int tab) {
    // 限定到允许直达的工具，避免切换其他表单内部的选项。
    QTabWidget *tabs = nullptr;
    if (page == 1)
        tabs = pages->widget(page)->findChild<QTabWidget *>();
    else if (page == 5)
        tabs = qobject_cast<QTabWidget *>(pages->widget(page));
    if (!tabs || tab < 0 || tab >= tabs->count() || !tabs->isTabEnabled(tab))
        return false;
    tabs->setCurrentIndex(tab);
    return true;
}

void ToolsPanel::inspectBytes(const QByteArray &data) {
    setPage(0);
    updateBytes(data);
}
