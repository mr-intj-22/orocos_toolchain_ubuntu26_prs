// MahonyAhrs: attitude and heading reference system after Mahony et al.
// ("Nonlinear complementary filters on the special orthogonal group", 2008),
// fed by two IMUs that run at different rates.
//
// The filter integrates the gyro and pulls the result towards the directions
// the accelerometer (gravity) and the magnetometer (north) point to, with a
// proportional and an integral gain. The integral term ends up cancelling
// the gyro bias.
//
// Use of the two units:
//   imu_b (fast, 6-axis): its gyro drives the integration; its accelerometer
//                         corrects roll and pitch at every sample.
//   imu_a (slow, 9-axis): its accelerometer and magnetometer add a correction
//                         at every sample; the magnetometer is the only
//                         source of heading.
// When one unit stops delivering, the other one takes over the integration.
// While both run, the difference of the two gyros tells the bias of imu_a
// relative to imu_b, so the bias estimate is ready for imu_a at once.
//
// The component has no period: it runs whenever a sample arrives on either
// event port.

#include <rtt/Port.hpp>
#include <rtt/Component.hpp>
#include <atomic>

#include "common.hpp"

namespace imu_ahrs {

class MahonyAhrs : public RTT::TaskContext {
    RTT::InputPort<ImuSample> imu_a_port_, imu_b_port_;
    RTT::OutputPort<AttitudeEstimate> estimate_port_;
    RTT::OutputPort<CycleStatus> status_port_;

    double kp_, ki_, expected_hz_, accel_gate_, source_timeout_, bias_transfer_time_;

    Quaternion q_;
    Vector3 integral_a_, integral_b_;   // integral feedback for the gyro of each unit
    Vector3 gyro_b_, gyro_difference_;  // newest imu_b rate; smoothed imu_a minus imu_b rate
    double last_a_, last_b_;            // stamp of the last sample used of each unit
    AttitudeEstimate estimate_;
    CycleStats stats_;
    std::atomic<bool> reset_request_;
    std::atomic<double> perturb_request_;

    /** Error between the measured and the expected direction of "up", as a body-frame rotation. */
    bool gravityError(const Vector3& accel, Vector3& error) const
    {
        double a = norm(accel);
        // an accelerometer only shows "up" while the body is not accelerating
        if (std::fabs(a - GRAVITY) > accel_gate_ * GRAVITY) return false;
        Vector3 expected = rotateInverse(q_, vec(0, 0, 1));
        error = cross((1.0 / a) * accel, expected);
        return true;
    }

    /**
     * Heading error from the magnetometer, as a body-frame rotation.
     *
     * Only the horizontal part of the field is used, and the error is a
     * rotation about the vertical: the magnetometer corrects heading with the
     * full gain whatever the dip of the field, and cannot disturb roll and
     * pitch.
     */
    bool northError(const Vector3& mag, Vector3& error) const
    {
        Vector3 h = rotate(q_, mag);                       // measured field in the world frame
        if (std::sqrt(h.x * h.x + h.y * h.y) < 1e-6) return false;
        double heading_error = std::atan2(h.y, h.x);       // north is the world x axis
        error = rotateInverse(q_, vec(0, 0, -heading_error));
        return true;
    }

    /** One filter step. use_gyro is false for a correction that comes between two gyro samples. */
    void step(const Vector3& gyro, bool use_gyro, const Vector3& error, Vector3& integral, double dt)
    {
        integral = integral + (ki_ * dt) * error;
        Vector3 rate = kp_ * error;
        if (use_gyro) rate = rate + gyro + integral;
        q_ = integrate(q_, rate, dt);
    }

    static double elapsed(double stamp, double& last)
    {
        double dt = last > 0 ? stamp - last : 0;
        last = stamp;
        return dt < 0 ? 0 : (dt > 0.05 ? 0.05 : dt);
    }

public:
    MahonyAhrs(const std::string& name)
        : RTT::TaskContext(name, PreOperational),
          imu_a_port_("imu_a"), imu_b_port_("imu_b"), estimate_port_("estimate"), status_port_("status"),
          kp_(1.0), ki_(0.05), expected_hz_(0), accel_gate_(0.15), source_timeout_(0.03), bias_transfer_time_(2.0),
          last_a_(0), last_b_(0), reset_request_(false), perturb_request_(0)
    {
        ports()->addEventPort(imu_a_port_).doc("Slow 9-axis unit");
        ports()->addEventPort(imu_b_port_).doc("Fast 6-axis unit");
        ports()->addPort(estimate_port_).doc("Estimated attitude");
        ports()->addPort(status_port_).doc("Cycle timing, once per second");

        addProperty("kp", kp_).doc("Proportional gain [1/s]: how fast the estimate follows accelerometer and magnetometer");
        addProperty("ki", ki_).doc("Integral gain [1/s^2]: how fast the gyro bias is learned");
        addProperty("expected_hz", expected_hz_).doc("Update rate to compare the timing against; 0 reports the longest gap between two updates instead");
        addProperty("accel_gate", accel_gate_).doc("Ignore the accelerometer when its norm is off by more than this fraction of 1 g");
        addProperty("source_timeout", source_timeout_).doc("A unit that sent nothing for this long is considered silent [s]");

        addProperty("bias_transfer_time", bias_transfer_time_).doc("Smoothing time of the gyro difference used to carry the bias estimate over to imu_a [s]");

        addOperation("reset", &MahonyAhrs::reset, this, RTT::ClientThread)
            .doc("Forget everything: level attitude, zero bias");
        addOperation("perturb", &MahonyAhrs::perturb, this, RTT::ClientThread)
            .doc("Turn the estimate away from the truth, to watch it converge").arg("degrees", "Size of the error");
        clear();
        estimate_ = AttitudeEstimate();
        estimate_.attitude = q_;
    }

    void reset() { reset_request_ = true; }
    void perturb(double degrees) { perturb_request_ = degrees; }

    void clear()
    {
        q_ = identity();
        integral_a_ = integral_b_ = gyro_b_ = gyro_difference_ = vec(0, 0, 0);
    }

    bool configureHook()
    {
        estimate_port_.setDataSample(estimate_);
        status_port_.setDataSample(stats_.status);
        return true;
    }

    bool startHook()
    {
        last_a_ = last_b_ = 0;
        stats_.start(this, expected_hz_);
        return true;
    }

    void updateHook()
    {
        if (reset_request_.exchange(false)) {
            clear();
            estimate_.updates = 0;
        }
        double degrees = perturb_request_.exchange(0);
        if (degrees != 0)
            q_ = integrate(q_, (degrees * DEG / std::sqrt(3.0)) * vec(1, -1, 1), 1.0);

        bool updated = false;
        ImuSample s;
        Vector3 error, part;

        if (imu_b_port_.read(s) == RTT::NewData) {
            double dt = elapsed(s.stamp, last_b_);
            error = vec(0, 0, 0);
            if (gravityError(s.accel, part)) error = error + part;
            step(s.gyro, true, error, integral_b_, dt);
            gyro_b_ = s.gyro;
            estimate_.stamp = s.stamp;
            updated = true;
        }

        if (imu_a_port_.read(s) == RTT::NewData) {
            double dt = elapsed(s.stamp, last_a_);
            error = vec(0, 0, 0);
            if (gravityError(s.accel, part)) error = error + part;
            if (s.has_mag && northError(s.mag, part)) error = error + part;
            // imu_b integrates as long as it is alive; then this is a correction only
            bool b_alive = last_b_ > 0 && s.stamp - last_b_ < source_timeout_;
            if (b_alive) {
                step(s.gyro, false, error, integral_b_, dt);
                // Both gyros measure the same rate, so their difference is the
                // difference of their biases. Keep the bias of imu_a up to
                // date with it, ready for the moment imu_b falls silent.
                gyro_difference_ = gyro_difference_ + (dt / bias_transfer_time_) * (s.gyro - gyro_b_ - gyro_difference_);
                integral_a_ = integral_b_ - gyro_difference_;
            } else {
                step(s.gyro, true, error, integral_a_, dt);
            }
            if (s.stamp > estimate_.stamp) estimate_.stamp = s.stamp;
            updated = true;
        }

        if (!updated) return;

        bool b_in_use = last_b_ > 0 && estimate_.stamp - last_b_ < source_timeout_;
        estimate_.gyro_source = b_in_use ? 2 : 1;
        // the integral term cancels the bias, so the bias is its negative
        estimate_.gyro_bias = -1.0 * (b_in_use ? integral_b_ : integral_a_);
        estimate_.attitude = q_;
        ++estimate_.updates;
        estimate_port_.write(estimate_);

        if (stats_.tick(now())) status_port_.write(stats_.status);
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::MahonyAhrs)
