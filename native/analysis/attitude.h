#pragma once

#include "analysis_common.h"

#include <QElapsedTimer>
#include <QQuaternion>
#include <QVector3D>

namespace wavetrace::analysis {
// 右手系 Z-Y-X 旋转，输出顺序为横滚、俯仰、偏航，单位为度。
QVector3D angles(const QQuaternion &rot);

struct Orientation {
    enum Mode { Idle, Quaternion, Euler, Both, Accel, Gyro };
    Mode mode = Idle;
    QQuaternion raw, reference;
    QVector3D rpy;
    QElapsedTimer arrival;
    qint64 last = 0;
    double blend = .04;
    bool radians = false, mps = false, relative = false;
    std::array<QString, 6> mapping;
    static QString normalized(QString s);
    void clear();
    QString source() const;
    QQuaternion shown() const;
    bool feed(qint64 ms, const QMap<QString, double> &values);
};

struct AxisView : QWidget {
    Orientation *model;
    // 页面工具条重设视角时增加版本号，后续读数刷新不重置前端拖动的视角。
    double azimuth, tilt;
    int cameraRevision = 0;
    bool guides = true;
    explicit AxisView(Orientation *att);
    void camera();
    void camera(double a, double t);
};
} // namespace wavetrace::analysis
