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
    relative = false;
    mode = Idle;
    lastGyro = missing;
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

bool Orientation::feed(double ms, const QMap<QString, double> &values) {
    const bool custom =
        std::any_of(mapping.begin(), mapping.end(), [](const QString &s) { return !s.isEmpty(); });
    QMap<QString, double> v;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (std::isfinite(it.value()))
            v.insert(normalized(it.key()), it.value());
    auto commit = [&](Mode m, QQuaternion q) {
        raw = q.normalized();
        if (m == Gyro || m == Both)
            lastGyro = ms;
        else if (m != Accel)
            lastGyro = missing;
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
    const double magnitude = std::hypot(x, y, z);
    const double g = magnitude / (mps ? 9.80665 : 1.);
    bool accel = g >= .2 && g <= 8, gyro = std::isfinite(gx) && std::isfinite(gy) && std::isfinite(gz);
    if (!accel && !gyro)
        return false;
    const bool first = mode == Idle || mode == Quaternion || mode == Euler;
    QQuaternion pose = first ? QQuaternion() : raw;
    // 角速度以机体坐标表示，按样本间隔右乘增量。跨越 500 ms 的间断不积分。
    // 分包的加速度只参与重力校正，不能截短两次角速度之间的积分时间。
    const double dt = (ms - lastGyro) * .001;
    const bool recentGyro = dt >= 0 && dt <= .5;
    if (gyro && recentGyro && dt > 0) {
        const double speed = std::hypot(gx, gy, gz);
        if (speed > 0 && std::isfinite(speed)) {
            const double half = speed * dt * (radians ? .5 : pi / 360.);
            const double s = std::sin(half);
            const QQuaternion step(std::cos(half), gx / speed * s, gy / speed * s, gz / speed * s);
            pose = (pose * step).normalized();
        }
    }
    if (accel && (first || (!gyro && !std::isfinite(lastGyro)))) {
        // 仅靠重力无法测偏航。竖直时也不能由接近零的分量（含负零）确定横滚。
        const double yz = std::hypot(y, z);
        const double roll = yz < magnitude * 1e-6 ? 0 : std::atan2(y, z) * 180. / pi;
        const double pitch = std::atan2(-x, yz) * 180. / pi;
        pose = body(QVector3D(roll, pitch, 0));
    } else if (accel) {
        // 在世界系将实测重力方向向 +Z 拉回，不在俯仰 ±90° 附近插值欧拉角。
        const auto up = pose.rotatedVector(QVector3D(x / magnitude, y / magnitude, z / magnitude));
        const double h = std::hypot(up.x(), up.y());
        if (h > 1e-7 || up.z() < 0) {
            const QVector3D axis = h > 1e-7 ? QVector3D(up.y() / h, -up.x() / h, 0) : QVector3D(1, 0, 0);
            const double tilt = std::atan2(h, up.z()) * 180. / pi;
            const double gain = gyro || recentGyro ? blend : 1.;
            pose = QQuaternion::fromAxisAndAngle(axis, gain * tilt) * pose;
        }
    }
    return commit(accel ? (gyro ? Both : Accel) : Gyro, pose);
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
