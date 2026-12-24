#include "attitude.h"

#include <QVariant>
#include <algorithm>
#include <cmath>

namespace wavetrace::analysis {
double wrap(double deg) {
    return std::remainder(deg, 360.);
}
QQuaternion body(const QVector3D &rpy) {
    return QQuaternion::fromAxisAndAngle(0, 0, 1, rpy.z()) * QQuaternion::fromAxisAndAngle(0, 1, 0, rpy.y()) *
           QQuaternion::fromAxisAndAngle(1, 0, 0, rpy.x());
}
QVector3D angles(const QQuaternion &rot) {
    auto m = rot.normalized().toRotationMatrix();
    const double h = std::hypot(m(0, 0), m(1, 0)), d = 180. / pi;
    return QVector3D(float(h < 1e-6 ? 0 : d * std::atan2(m(2, 1), m(2, 2))),
                     float(d * std::atan2(-m(2, 0), h)),
                     float(d * (h < 1e-6 ? std::atan2(-m(0, 1), m(1, 1)) : std::atan2(m(1, 0), m(0, 0)))));
}

QString Orientation::normalized(QString s) {
    s = s.toLower();
    s.remove('_');
    s.remove('.');
    s.remove(' ');
    s.remove('-');
    return s;
}

void Orientation::clear() {
    raw = reference = QQuaternion();
    rpy = {};
    relative = false;
    mode = Idle;
    last = 0;
    arrival.invalidate();
}

QString Orientation::source() const {
    static const QStringList names{
        "等待 IMU、欧拉角或四元数", "四元数", "欧拉角", "六轴互补滤波", "加速度计", "陀螺仪"};
    return names.at(mode) +
           (mode == Idle ? QString() : (arrival.elapsed() > 2000 ? "  ·  保留末帧" : "  ·  接收中"));
}

QQuaternion Orientation::shown() const {
    return relative ? reference.conjugated() * raw : raw;
}

bool Orientation::feed(qint64 ms, const QMap<QString, double> &values) {
    const bool custom =
        std::any_of(mapping.begin(), mapping.end(), [](const QString &s) { return !s.isEmpty(); });
    QMap<QString, double> v;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (std::isfinite(it.value()))
            v.insert(normalized(it.key()), it.value());
    auto commit = [&](Mode m, QQuaternion q) {
        raw = q.normalized();
        last = ms;
        mode = m;
        arrival.start();
        return true;
    };
    if (!custom) {
        double w = v.value("qw", missing), x = v.value("qx", missing), y = v.value("qy", missing),
               z = v.value("qz", missing);
        double norm = std::hypot(std::hypot(w, x), std::hypot(y, z));
        if (std::isfinite(norm) && norm > 1e-12)
            return commit(Quaternion, QQuaternion(w / norm, x / norm, y / norm, z / norm));
        double roll = v.value("roll", v.value("rolldeg", missing)),
               pitch = v.value("pitch", v.value("pitchdeg", missing)),
               yaw = v.value("yaw", v.value("yawdeg", missing));
        if (std::isfinite(roll) && std::isfinite(pitch) && std::isfinite(yaw))
            return commit(Euler, body(QVector3D(wrap(roll), wrap(pitch), wrap(yaw))));
    }
    static const std::array<QStringList, 6> keys{{{"ax", "accx", "accelx", "accelerationx"},
                                                  {"ay", "accy", "accely", "accelerationy"},
                                                  {"az", "accz", "accelz", "accelerationz"},
                                                  {"gx", "gyrox", "gyroscopex", "wx", "omegax"},
                                                  {"gy", "gyroy", "gyroscopey", "wy", "omegay"},
                                                  {"gz", "gyroz", "gyroscopez", "wz", "omegaz"}}};
    auto get = [&](int j) {
        if (!mapping[j].isEmpty())
            return values.value(mapping[j], missing);
        for (auto &k : keys[j])
            if (v.contains(k))
                return v.value(k);
        return missing;
    };
    double x = get(0), y = get(1), z = get(2), gx = get(3), gy = get(4), gz = get(5);
    // 加速度先换算为 g，角速度在积分前统一换算为度每秒。
    double g = std::hypot(x, y, z) / (mps ? 9.80665 : 1.);
    bool accel = g >= .2 && g <= 8, gyro = std::isfinite(gx) && std::isfinite(gy) && std::isfinite(gz);
    if (!accel && !gyro)
        return false;
    const bool first = mode == Idle || mode == Quaternion || mode == Euler;
    if (first)
        rpy = {};
    // 用采样时间积分，不使用界面刷新时间。跨越 500 ms 的间断不积分，避免姿态突跳。
    double dt = (double(ms) - last) * .001;
    if (gyro && !first && dt > 0 && dt <= .5) {
        double scale = dt * (radians ? 180. / pi : 1.);
        rpy.setX(wrap(rpy.x() + gx * scale));
        rpy.setY(std::clamp(rpy.y() + gy * scale, -89.9, 89.9));
        rpy.setZ(wrap(rpy.z() + gz * scale));
    }
    if (accel) {
        double alpha = first || !gyro ? 1. : blend;
        double roll = std::atan2(y, z) * 180. / pi, pitch = std::atan2(-x, std::hypot(y, z)) * 180. / pi;
        rpy.setX(wrap(rpy.x() + alpha * wrap(roll - rpy.x())));
        rpy.setY(std::clamp(rpy.y() + alpha * (pitch - rpy.y()), -89.9, 89.9));
    }
    return commit(accel ? (gyro ? Both : Accel) : Gyro, body(rpy));
}

AxisView::AxisView(Orientation *att) : model(att) {
    setProperty("webCanvas", "attitude");
    setMinimumSize(260, 170);
    setToolTip("拖动旋转视角，右键或 Shift 拖动平移，滚轮缩放，双击或 Home 复位");
    camera();
}

void AxisView::camera() {
    camera(-135, 55);
}

void AxisView::camera(double a, double t) {
    ++cameraRevision;
    azimuth = a;
    tilt = t;
}
} // namespace wavetrace::analysis
