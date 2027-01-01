#pragma once
#include <QtWidgets>
#include "session/session.h"
#include "transport/link.h"
#include "transport/data_share.h"
#include "transport/rate_meter.h"
#include "analysis/analysis.h"
#include "protocol/protocol.h"
#include "tools/tools.h"
#include "automation/automation.h"

class SessionBridge;

// 每个工作台窗口独占一个设备连接、一组解析状态和一条回放时间轴。
class Workbench final : public QMainWindow {
public:
    explicit Workbench(bool temporary = false);
    ~Workbench() override;
    void openFile(const QString &path);

protected:
    void closeEvent(QCloseEvent *) override;

private:
    friend class SessionBridge;
    friend class LocalControl;
    void setupDashboard();
    void followScreen(QScreen *target);
    QMetaObject::Connection screenAreaConnection;
    SessionBridge *webSession = nullptr;
    QWidget *models = nullptr;

    // 窗口布局与跨页面信号绑定
    void setup();
    void bindSession();
    void navigate(int group, int tab = 0);
    void updateState();
    void setupLog();
    QWidget *projects();
    QWidget *player();
    QWidget *editor();
    void notify(const QString &text, bool error = false);

    // 实时采集与离线回放共用同一条事件处理路径
    void log(Event event);
    void ingest(Event event);
    void shareAuxiliary(const QString &source, const QString &peer, const QByteArray &data);
    DataShare dataShare;
    RateMeter meter;
    WaveProtocol::Stream traceStream;
    void flush();
    void reveal(quint64 frame);
    void clearSession();
    void prepare(const QByteArray &bytes);
    QByteArray outgoing() const;
    bool dispatch(const QByteArray &bytes);
    void transmit();
    void toggleConnection();

    // 录制、定位与区间导出
    void record();
    QString startRecord(const QString &path, bool exclusive);
    QString finishRecord();
    QString loadTrace(const QString &path);
    QString exportSlice(const QString &path, int start, int end);
    QJsonObject playbackState() const;
    QJsonObject playbackCommand(const QJsonObject &request);
    QJsonObject recordSettings() const;
    void setRecordSettings(const QJsonObject &settings);
    void refreshPlayer();
    void restoreTraceSeed(const TraceSeed &seed);
    void importMark(const QString &text, int n, qint64 time, bool imported);
    void playbackFailed();
    void exitReplay();
    void step(int to, qint64 target = -1);
    void seek(int to);
    void play();
    double playbackTime() const;
    void saveSlice();
    void mark(const QString &title, int index = 0, bool imported = false);

    // 本机配置、只读导入与最近打开的文件
    void rememberProject(const QString &path);
    static bool isCurrentProject(const QJsonObject &obj);
    QJsonObject project() const;
    void applyProject(const QJsonObject &);
    void exportLog();
    QString design = "mist";
    bool senderOpen = false, split = false, sidebar = true;

    bool temporary = false;
    int current = 1, tab = 0;
    LinkPanel *link;
    ProtocolPanel *protocol;
    ToolsPanel *tools;
    AnalysisPanel *analysis;
    AutomationPanel *automation;
    QWidget *sendPanel, *projectPage, *playPage, *replayBar;
    QPushButton *sendBtn, *playBtn;
    QCheckBox *loop, *showRaw;
    QSpinBox *period;
    QComboBox *parser, *encoding, *viewMode, *direction, *format, *ending, *history, *commands, *speed;
    QLineEdit *search, *projectName = nullptr;
    QPlainTextEdit *input = nullptr;
    QLabel *preview, *position, *traceName;
    EventModel *model;
    QSortFilterProxyModel *filter;
    QListWidget *marks, *recent;
    QSlider *slider;

    // 采集和录制与控件刷新解耦，回放时禁止访问真实设备。
    QTimer tick, cycle, playerTimer;
    QElapsedTimer elapsed, rateClock;
    QString pendingSource, replaySource, replayTransport;
    qint64 routeGeneration = 0, replayRoute = -1;
    Recorder recorder;
    QVector<Event> visible, queue, rawCache, rawQueue;
    TraceArchive trace;
    QComboBox *volumeMode;
    QSpinBox *volumeLimit;
    QLineEdit *timeOffset;
    QLabel *volumeHint, *offsetInfo;
    QPushButton *locateTime, *saveClip, *previousPart, *nextPart;
    qint64 cursorTime = 0;
    bool replayCustom = false;
    QString replayError;
    QHash<quint64, Event> references;
    qsizetype referenceBytes = 0;
    QQueue<quint64> refOrder;
    QString recordName;
    QJsonObject defaults;
    QByteArray selected;
    quint64 nextId = 0, selectedId = 0, rx = 0, tx = 0, prevRx = 0;
    double rate = 0;
    int cursor = 0;
    double playbackAnchor = 0, playbackRate = 1;
    bool replay = false, seeking = false, wasActive = false;
    QJsonObject savedProject;
    QSpinBox *rangeStart, *rangeEnd;
};
