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
    // 返回波形、姿态和 FFT 共用的采样毫秒坐标，无效设备时戳返回 NaN。
    double addSample(qint64 timeMs, quint64 id, const QMap<QString, double> &values, quint64 batch = 0,
                     const QByteArray &bytes = {}, const QString &note = {});
    void addDecodeError(qint64 timeMs, quint64 id, quint64 batch, const QByteArray &bytes, const QString &note);
    void setReplayMode(bool replay);
    void advanceReplayTime(qint64 timeMs);
    void finishPendingCapture();
    void clearData();
    void setPage(int page); // 0 波形，1 姿态，2 频谱。
    QJsonObject orientationSettings() const;
    QJsonObject scopeMetrics() const;
    QJsonObject scopeTriggerState() const;
    QJsonObject clockState() const;
    QJsonObject timeline() const;
    QJsonObject frameInfo(quint64 id, bool payload = false) const;
    QJsonObject scopeCommand(const QJsonObject &request);
    void refreshSpectrum();
    QJsonObject spectrumState();
    void setSpectrumChannel(const QString &name);
    void setSpectrumPaused(bool paused);
    QJsonObject settings() const;
    void setSettings(const QJsonObject &settings);
    bool selectFrame(quint64 id);

signals:
    void samplesCleared();
    void samplingChanged();
    void frameSelected(quint64 id);
    void alarm(quint64 id, const QString &message);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
