// MadgwickAhrs: attitude filter after Madgwick, "An efficient orientation
// filter for inertial and inertial/magnetic sensor arrays" (2010).
//
// The filter integrates the gyro and, with every reading, moves the estimate
// down the gradient of the error between the measured and the expected
// reference direction (gravity or the magnetic field). Only the direction of
// the gradient is used; the gain beta sets the speed. The correction
// therefore has a constant speed, whatever the size of the error. A second
// gain, zeta, lets the direction of the gradient correct the gyro bias.
//
// The gradients are those of the paper, for an attitude quaternion from body
// to world, gravity reference (0, 0, 1) and field reference (bx, 0, bz). The
// paper's update  dq/dt = -beta * gradient / |gradient|  is the rotation rate
// -2 beta q* (x) gradient / |gradient|  in the body frame, which is what
// error() returns without the gain.
//
// How the sensors and their time stamps are handled is in AhrsBase.hpp.

#include <rtt/Component.hpp>

#include "AhrsBase.hpp"

namespace imu_ahrs {

class MadgwickAhrs : public AhrsBase {
    double beta_, zeta_;

protected:
    Vector3 error(const Quaternion& q, const Vector3* accel, const Vector3* mag) const
    {
        const double q0 = q.w, q1 = q.x, q2 = q.y, q3 = q.z;
        double g0 = 0, g1 = 0, g2 = 0, g3 = 0;     // gradient of the objective function

        if (accel) {
            Vector3 a = (1.0 / norm(*accel)) * *accel;
            // f_g: expected minus measured direction of gravity; gradient = J_g^T f_g
            double f1 = 2 * (q1 * q3 - q0 * q2) - a.x;
            double f2 = 2 * (q0 * q1 + q2 * q3) - a.y;
            double f3 = 2 * (0.5 - q1 * q1 - q2 * q2) - a.z;
            g0 += -2 * q2 * f1 + 2 * q1 * f2;
            g1 +=  2 * q3 * f1 + 2 * q0 * f2 - 4 * q1 * f3;
            g2 += -2 * q0 * f1 + 2 * q3 * f2 - 4 * q2 * f3;
            g3 +=  2 * q1 * f1 + 2 * q2 * f2;
        }

        if (mag) {
            Vector3 m = (1.0 / norm(*mag)) * *mag;
            // reference field: the measured one, turned to the world frame and
            // made to point north, so that an error in its dip does no harm
            Vector3 h = rotate(q, m);
            double bx = std::sqrt(h.x * h.x + h.y * h.y), bz = h.z;
            // f_b: expected minus measured direction of the field; gradient = J_b^T f_b
            double f1 = 2 * bx * (0.5 - q2 * q2 - q3 * q3) + 2 * bz * (q1 * q3 - q0 * q2) - m.x;
            double f2 = 2 * bx * (q1 * q2 - q0 * q3) + 2 * bz * (q0 * q1 + q2 * q3) - m.y;
            double f3 = 2 * bx * (q0 * q2 + q1 * q3) + 2 * bz * (0.5 - q1 * q1 - q2 * q2) - m.z;
            g0 += -2 * bz * q2 * f1 + (-2 * bx * q3 + 2 * bz * q1) * f2 + 2 * bx * q2 * f3;
            g1 +=  2 * bz * q3 * f1 + ( 2 * bx * q2 + 2 * bz * q0) * f2 + (2 * bx * q3 - 4 * bz * q1) * f3;
            g2 += (-4 * bx * q2 - 2 * bz * q0) * f1 + (2 * bx * q1 + 2 * bz * q3) * f2 + (2 * bx * q0 - 4 * bz * q2) * f3;
            g3 += (-4 * bx * q3 + 2 * bz * q1) * f1 + (-2 * bx * q0 + 2 * bz * q2) * f2 + 2 * bx * q1 * f3;
        }

        double g_norm = std::sqrt(g0 * g0 + g1 * g1 + g2 * g2 + g3 * g3);
        if (g_norm < 1e-12) return vec(0, 0, 0);
        Quaternion w = conjugate(q) * quat(g0 / g_norm, g1 / g_norm, g2 / g_norm, g3 / g_norm);
        return vec(-2 * w.x, -2 * w.y, -2 * w.z);
    }
    double proportionalGain() const { return beta_; }
    double integralGain() const { return zeta_; }

public:
    MadgwickAhrs(const std::string& name) : AhrsBase(name), beta_(0.1), zeta_(0.01)
    {
        addProperty("beta", beta_).doc("Gain [rad/s]: speed at which the estimate moves towards accelerometer and magnetometer");
        addProperty("zeta", zeta_).doc("Gain [rad/s^2]: speed at which the gyro bias is learned");
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::MadgwickAhrs)
