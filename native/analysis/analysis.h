#pragma once

#include <QJsonObject>
#include <QMap>
#include <QWidget>
#include <memory>

class AnalysisPanel final : public QWidget {
    Q_OBJECT
public:
    explicit AnalysisPanel(QWidget *parent = nullptr);
    ~AnalysisPanel() override;
    // 入参是采样毫秒时间和会话内帧号。时间相同的帧仍独立保存。
    void addSample(qint64 timeMs, quint64 id, const QMap<QString, double> &values);
    void setReplayMode(bool replay);
    void advanceReplayTime(qint64 timeMs);
    void finishPendingCapture();
    void clearData();
    void setPage(int page); // 0 波形，1 姿态，2 频谱。
    QJsonObject orientationSettings() const;
    QJsonObject scopeMetrics() const;
    QJsonObject scopeTriggerState() const;
    void refreshSpectrum();
    QJsonObject spectrumState();
    void setSpectrumChannel(const QString &name);
    void setSpectrumPaused(bool paused);
    QJsonObject settings() const;
    void setSettings(const QJsonObject &settings);
    void selectFrame(quint64 id);

signals:
    void frameSelected(quint64 id);
    void alarm(quint64 id, const QString &message);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
