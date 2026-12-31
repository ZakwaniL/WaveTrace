#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <functional>
#include <memory>

// 每个串口、探针或回放会话独立维护分包、时钟和调度上下文。
class RtosModel final {
public:
    RtosModel();
    ~RtosModel();
    RtosModel(RtosModel &&) noexcept;
    RtosModel &operator=(RtosModel &&) noexcept;

    void reset(bool keepPartialFrame = false);
    // 只将通过帧校验和内容校验的完整二进制包交给录制器，排除混入的普通日志。
    void feed(const QByteArray &bytes, const std::function<void(const QByteArray &)> &onFrame = {});
    QJsonObject snapshot() const;
    quint64 revision() const;
    // 最后一个有效帧的单调包头时刻，供录制回放建立时间索引。
    qint64 frameTimeUs() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
