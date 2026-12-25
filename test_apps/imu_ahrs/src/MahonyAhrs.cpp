// MahonyAhrs: attitude filter after Mahony, Hamel and Pflimlin, "Nonlinear
// complementary filters on the special orthogonal group" (2008).
//
// The filter turns the estimate with the gyro rate plus a correction that is
// proportional to the error between the measured and the expected reference
// directions (gain kp). The integral of that error (gain ki) estimates the
// gyro bias. The correction is proportional to the error, so the estimate
// converges exponentially.
//
// How the sensors and their time stamps are handled is in AhrsBase.hpp.

#include <rtt/Component.hpp>

#include "AhrsBase.hpp"

namespace imu_ahrs {

class MahonyAhrs : public AhrsBase {
    double kp_, ki_;

protected:
    Vector3 error(const Quaternion& q, const Vector3* accel, const Vector3* mag) const
    {
        Vector3 e = vec(0, 0, 0);
        if (accel) {
            // measured direction of "up" against the expected one
            Vector3 expected = rotateInverse(q, vec(0, 0, 1));
            e = e + cross((1.0 / norm(*accel)) * *accel, expected);
        }
        if (mag) {
            // Only the horizontal part of the field is used, and the error is
            // a rotation about the vertical: the magnetometer corrects heading
            // with the full gain whatever the dip of the field, and cannot
            // disturb roll and pitch.
            Vector3 h = rotate(q, *mag);                       // measured field in the world frame
            if (std::sqrt(h.x * h.x + h.y * h.y) > 1e-6) {
                double heading_error = std::atan2(h.y, h.x);   // north is the world x axis
                e = e + rotateInverse(q, vec(0, 0, -heading_error));
            }
        }
        return e;
    }
    double proportionalGain() const { return kp_; }
    double integralGain() const { return ki_; }

public:
    MahonyAhrs(const std::string& name) : AhrsBase(name), kp_(1.0), ki_(0.05)
    {
        addProperty("kp", kp_).doc("Proportional gain [1/s]: how fast the estimate follows accelerometer and magnetometer");
        addProperty("ki", ki_).doc("Integral gain [1/s^2]: how fast the gyro bias is learned");
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::MahonyAhrs)
