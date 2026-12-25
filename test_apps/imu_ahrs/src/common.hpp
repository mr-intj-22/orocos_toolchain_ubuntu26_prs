#ifndef IMU_AHRS_COMMON_HPP
#define IMU_AHRS_COMMON_HPP

// Small helpers shared by the components: time, vector and quaternion maths
// on the message types, and cycle timing statistics. Nothing here allocates.

#include <cmath>
#include <time.h>

#include <rtt/TaskContext.hpp>
#include <rtt/Activity.hpp>
#include <rtt/os/ThreadInterface.hpp>

#include "../msgs/imu_ahrs_msgs.hpp"

namespace imu_ahrs {

const double DEG = M_PI / 180.0;
const double GRAVITY = 9.80665;   // [m/s^2]

inline double now()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + 1e-9 * ts.tv_nsec;
}

inline Vector3 vec(double x, double y, double z) { Vector3 v; v.x = x; v.y = y; v.z = z; return v; }
inline Vector3 operator+(const Vector3& a, const Vector3& b) { return vec(a.x + b.x, a.y + b.y, a.z + b.z); }
inline Vector3 operator-(const Vector3& a, const Vector3& b) { return vec(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vector3 operator*(double s, const Vector3& a) { return vec(s * a.x, s * a.y, s * a.z); }
inline double dot(const Vector3& a, const Vector3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double norm(const Vector3& a) { return std::sqrt(dot(a, a)); }
inline Vector3 cross(const Vector3& a, const Vector3& b)
{
    return vec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

inline Quaternion quat(double w, double x, double y, double z)
{
    Quaternion q; q.w = w; q.x = x; q.y = y; q.z = z; return q;
}
inline Quaternion identity() { return quat(1, 0, 0, 0); }
inline Quaternion operator*(const Quaternion& a, const Quaternion& b)
{
    return quat(a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
                a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w);
}
inline Quaternion conjugate(const Quaternion& q) { return quat(q.w, -q.x, -q.y, -q.z); }
inline Quaternion normalized(const Quaternion& q)
{
    double n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (n < 1e-12) return identity();
    return quat(q.w / n, q.x / n, q.y / n, q.z / n);
}
/** Rotation by the vector r [rad]: axis r / |r|, angle |r|. */
inline Quaternion fromRotationVector(const Vector3& r)
{
    double angle = norm(r);
    if (angle < 1e-12) return normalized(quat(1, 0.5 * r.x, 0.5 * r.y, 0.5 * r.z));
    double s = std::sin(0.5 * angle) / angle;
    return quat(std::cos(0.5 * angle), s * r.x, s * r.y, s * r.z);
}
/** Turn the attitude q (body to world) by the body-frame rate w for dt. */
inline Quaternion integrate(const Quaternion& q, const Vector3& w, double dt)
{
    return normalized(q * fromRotationVector(dt * w));
}
/** Body to world. */
inline Vector3 rotate(const Quaternion& q, const Vector3& v)
{
    Quaternion r = q * quat(0, v.x, v.y, v.z) * conjugate(q);
    return vec(r.x, r.y, r.z);
}
/** World to body. */
inline Vector3 rotateInverse(const Quaternion& q, const Vector3& v) { return rotate(conjugate(q), v); }
/** Angle of the rotation between two attitudes [rad]. */
inline double angleBetween(const Quaternion& a, const Quaternion& b)
{
    double d = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
    return 2.0 * std::acos(d > 1.0 ? 1.0 : d);
}

/**
 * Counts cycles and measures how far each period is from the nominal one.
 * tick() returns true once per second, when 'status' holds a new result.
 */
class CycleStats {
    double nominal_period_, last_, window_start_, max_dev_, exec_sum_;
    int count_, exec_count_;
public:
    CycleStatus status;

    CycleStats() : nominal_period_(0), last_(0), window_start_(0), max_dev_(0), exec_sum_(0), count_(0), exec_count_(0)
    {
        status = CycleStatus();
    }

    /** Call from startHook(): records the nominal rate and the scheduler the thread really got. */
    void start(RTT::TaskContext* tc, double nominal_hz)
    {
        nominal_period_ = nominal_hz > 0 ? 1.0 / nominal_hz : 0;
        last_ = 0; count_ = 0; max_dev_ = 0; exec_sum_ = 0; exec_count_ = 0;
        status = CycleStatus();
        status.nominal_hz = nominal_hz;
        RTT::base::ActivityInterface* act = tc->getActivity();
        if (act && act->thread()) {
            status.scheduler = act->thread()->getScheduler();
            status.priority = act->thread()->getPriority();
        }
    }

    /** Optional: the computing time of one cycle [s]. */
    void addExecution(double seconds) { exec_sum_ += seconds; ++exec_count_; }

    bool tick(double t)
    {
        if (last_ == 0) { last_ = window_start_ = t; return false; }
        double dev = std::fabs((t - last_) - nominal_period_);
        if (dev > max_dev_) max_dev_ = dev;
        last_ = t;
        ++count_;
        if (t - window_start_ < 1.0) return false;
        status.stamp = t;
        status.measured_hz = count_ / (t - window_start_);
        status.max_jitter_us = 1e6 * max_dev_;
        status.mean_exec_us = exec_count_ ? 1e6 * exec_sum_ / exec_count_ : 0;
        window_start_ = t; count_ = 0; max_dev_ = 0; exec_sum_ = 0; exec_count_ = 0;
        return true;
    }
};

} // namespace imu_ahrs

#endif
