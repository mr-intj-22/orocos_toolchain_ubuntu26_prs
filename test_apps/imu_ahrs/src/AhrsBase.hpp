#ifndef IMU_AHRS_AHRS_BASE_HPP
#define IMU_AHRS_AHRS_BASE_HPP

// AhrsBase: what the attitude filters of this application have in common.
//
// It takes the samples of two IMUs and a magnetometer, which all run at
// different rates and are not synchronised, and feeds them to a filter. A
// filter derives from it and implements one function, error(): the rotation
// that a set of measurements asks for.
//
// Use of the sensors:
//   imu_b (fast): its gyro drives the integration; its accelerometer corrects
//                 roll and pitch at every sample.
//   imu_a (slow): its accelerometer adds a correction at every sample.
//   mag:          the only source of heading. It is slow and its readings
//                 arrive late.
// When imu_b stops delivering, imu_a takes over the integration. While both
// run, the difference of the two gyros tells the bias of imu_a relative to
// imu_b, so its bias estimate is ready the moment it is needed.
//
// Time. Every sample carries the time of its measurement. The estimate is
// only as old as the newest gyro sample, but an accelerometer or magnetometer
// reading that corrects it can be from another moment: the magnetometer
// reading is tens of milliseconds old when it arrives, and the body may have
// turned several degrees since. Comparing an old reading with the present
// attitude would take that turn for an error. So the filter keeps a short
// history of how the body turned, and
//   1. evaluates each reading against the attitude at the time of its stamp
//      (interpolated between the gyro samples around it, or extrapolated with
//      the last rate if the reading is newer than the estimate),
//   2. applies the resulting correction, which is a rotation in the world
//      frame, to the present estimate,
//   3. weights it with the time since the previous reading of the same
//      sensor, so a sensor's influence does not depend on its rate.
// The property use_timestamps switches 1. off, to see what it is good for.
//
// Rate. The component has no period. It makes one step, and publishes one
// estimate, for every sample of the gyro that drives the integration: 800 Hz
// on imu_b, 200 Hz when imu_a has taken over. Readings of the other sensors
// do not produce an output of their own; they are folded in as corrections
// and show in the estimate of the next gyro step. Thanks to the time stamps
// it does not matter that they wait for it.

#include <rtt/Port.hpp>
#include <atomic>

#include "common.hpp"

namespace imu_ahrs {

class AhrsBase : public RTT::TaskContext {
    RTT::InputPort<ImuSample> imu_a_port_, imu_b_port_;
    RTT::InputPort<MagSample> mag_port_;
    RTT::OutputPort<AttitudeEstimate> estimate_port_;
    RTT::OutputPort<CycleStatus> status_port_;

    double expected_hz_, source_timeout_, bias_transfer_time_, bias_limit_dps_;
    bool use_timestamps_;

    Quaternion q_;                      // the estimate: body to world
    Vector3 bias_a_, bias_b_;           // estimated bias of the gyro of each unit [rad/s]
    Vector3 gyro_b_, gyro_difference_;  // newest imu_b rate; smoothed imu_a minus imu_b rate
    double last_a_, last_b_, last_mag_; // stamp of the last sample used of each sensor
    double pending_execution_;          // computing time of corrections not yet published [s]

    // How the body turned: the rates the estimate was integrated with,
    // accumulated into one rotation, and that rotation at the last gyro stamps.
    // The attitude at an earlier time t is  q_ * conjugate(turn_) * turn(t).
    enum { HISTORY = 128 };             // 160 ms at 800 Hz
    struct Past { double stamp; Quaternion turn; };
    Past history_[HISTORY];
    int newest_, stored_;
    Quaternion turn_;
    Vector3 last_rate_;

    AttitudeEstimate estimate_;
    CycleStats stats_;
    std::atomic<bool> reset_request_;
    std::atomic<double> perturb_request_;

    static double elapsed(double stamp, double& last)
    {
        double dt = last > 0 ? stamp - last : 0;
        last = stamp;
        return dt < 0 ? 0 : (dt > 0.05 ? 0.05 : dt);
    }

    void clear()
    {
        q_ = turn_ = identity();
        bias_a_ = bias_b_ = gyro_b_ = gyro_difference_ = last_rate_ = vec(0, 0, 0);
        newest_ = stored_ = 0;
    }

    /**
     * Learn the gyro bias from an error, within bounds: a large attitude error
     * (after a reset, say) would otherwise be taken for a large bias, and the
     * filter would need a long time to forget it.
     */
    void learnBias(Vector3& bias, const Vector3& e, double dt) const
    {
        bias = bias - (integralGain() * dt) * e;
        double size = norm(bias), limit = bias_limit_dps_ * DEG;
        if (size > limit) bias = (limit / size) * bias;
    }

    /** The estimate as it was, or will be, at time t. */
    Quaternion attitudeAt(double t) const
    {
        if (!use_timestamps_ || stored_ == 0) return q_;
        const Past& last = history_[newest_];
        Quaternion turn;
        if (t >= last.stamp) {
            double ahead = t - last.stamp;
            turn = integrate(turn_, last_rate_, ahead > 0.05 ? 0.05 : ahead);
        } else {
            int i = newest_, older = (newest_ + HISTORY - 1) % HISTORY;
            for (int n = 1; n < stored_ && history_[older].stamp > t; ++n) {
                i = older;
                older = (older + HISTORY - 1) % HISTORY;
            }
            // history_[older] is at or before t (or the oldest there is), history_[i] after it
            const Past& a = history_[older]; const Past& b = history_[i];
            double f = (b.stamp > a.stamp && t > a.stamp) ? (t - a.stamp) / (b.stamp - a.stamp) : 0;
            double sign = (a.turn.w * b.turn.w + a.turn.x * b.turn.x + a.turn.y * b.turn.y + a.turn.z * b.turn.z) < 0 ? -1 : 1;
            turn = normalized(quat(a.turn.w + f * (sign * b.turn.w - a.turn.w), a.turn.x + f * (sign * b.turn.x - a.turn.x),
                                   a.turn.y + f * (sign * b.turn.y - a.turn.y), a.turn.z + f * (sign * b.turn.z - a.turn.z)));
        }
        return normalized(q_ * conjugate(turn_) * turn);
    }

    /** A gyro sample: integrate, with the correction its accelerometer asks for. */
    void integrateSample(const ImuSample& s, Vector3& bias, double dt)
    {
        Vector3 e = accelUsable(s.accel) ? error(q_, &s.accel, 0) : vec(0, 0, 0);
        learnBias(bias, e, dt);
        last_rate_ = s.gyro - bias + proportionalGain() * e;
        q_ = integrate(q_, last_rate_, dt);
        turn_ = integrate(turn_, last_rate_, dt);
        newest_ = stored_ ? (newest_ + 1) % HISTORY : 0;
        if (stored_ < HISTORY) ++stored_;
        history_[newest_].stamp = s.stamp;
        history_[newest_].turn = turn_;
    }

    /** A reading without a gyro, taken at time stamp: only a correction. */
    void correct(double stamp, const Vector3* accel, const Vector3* mag, Vector3& bias, double dt)
    {
        Quaternion then = attitudeAt(stamp);
        // what the reading asks for is a rotation in the world frame; that
        // holds for the present estimate as well
        Vector3 e_world = rotate(then, error(then, accel, mag));
        learnBias(bias, rotateInverse(q_, e_world), dt);
        q_ = normalized(fromRotationVector((proportionalGain() * dt) * e_world) * q_);
    }

protected:
    double accel_gate_;

    /**
     * The rotation that would bring the attitude q in line with the
     * measurements, as a vector in the body frame of q. Its length is the
     * filter's measure of the error. accel or mag may be null.
     */
    virtual Vector3 error(const Quaternion& q, const Vector3* accel, const Vector3* mag) const = 0;
    /** Gain from error() to a rotation rate of the estimate. */
    virtual double proportionalGain() const = 0;
    /** Gain from error() to the rate of change of the gyro bias estimate. */
    virtual double integralGain() const = 0;

    /** An accelerometer only shows "up" while the body is not accelerating. */
    bool accelUsable(const Vector3& accel) const
    {
        return std::fabs(norm(accel) - GRAVITY) <= accel_gate_ * GRAVITY;
    }

public:
    AhrsBase(const std::string& name)
        : RTT::TaskContext(name, PreOperational),
          imu_a_port_("imu_a"), imu_b_port_("imu_b"), mag_port_("mag"),
          estimate_port_("estimate"), status_port_("status"),
          expected_hz_(0), source_timeout_(0.03), bias_transfer_time_(2.0), bias_limit_dps_(3.0), use_timestamps_(true),
          last_a_(0), last_b_(0), last_mag_(0), pending_execution_(0), reset_request_(false), perturb_request_(0), accel_gate_(0.15)
    {
        // the IMUs wake the component (imu_a has to, for when imu_b is silent);
        // the magnetometer is read along with them
        ports()->addEventPort(imu_a_port_).doc("Slow IMU");
        ports()->addEventPort(imu_b_port_).doc("Fast IMU");
        ports()->addPort(mag_port_).doc("Magnetometer");
        ports()->addPort(estimate_port_).doc("Estimated attitude");
        ports()->addPort(status_port_).doc("Cycle timing, once per second");

        addProperty("expected_hz", expected_hz_).doc("Update rate to compare the timing against; 0 reports the longest gap between two updates instead");
        addProperty("accel_gate", accel_gate_).doc("Ignore the accelerometer when its norm is off by more than this fraction of 1 g");
        addProperty("source_timeout", source_timeout_).doc("An IMU that sent nothing for this long is considered silent [s]");
        addProperty("bias_transfer_time", bias_transfer_time_).doc("Smoothing time of the gyro difference used to carry the bias estimate over to imu_a [s]");
        addProperty("bias_limit_dps", bias_limit_dps_).doc("Largest gyro bias the filter will believe in [deg/s]");
        addProperty("use_timestamps", use_timestamps_).doc("Evaluate each reading against the attitude at the time of its stamp; false compares it with the present attitude");

        addOperation("reset", &AhrsBase::reset, this, RTT::ClientThread)
            .doc("Forget everything: level attitude, zero bias");
        addOperation("perturb", &AhrsBase::perturb, this, RTT::ClientThread)
            .doc("Turn the estimate away from the truth, to watch it converge").arg("degrees", "Size of the error");
        clear();
        estimate_ = AttitudeEstimate();
        estimate_.attitude = q_;
    }

    void reset() { reset_request_ = true; }
    void perturb(double degrees) { perturb_request_ = degrees; }

    bool configureHook()
    {
        estimate_port_.setDataSample(estimate_);
        status_port_.setDataSample(stats_.status);
        return true;
    }

    bool startHook()
    {
        last_a_ = last_b_ = last_mag_ = 0;
        stats_.start(this, expected_hz_);
        return true;
    }

    void updateHook()
    {
        double begin = now();
        if (reset_request_.exchange(false)) {
            clear();
            estimate_.updates = 0;
        }
        double degrees = perturb_request_.exchange(0);
        if (degrees != 0)
            q_ = normalized(fromRotationVector((degrees * DEG / std::sqrt(3.0)) * vec(1, -1, 1)) * q_);

        bool stepped = false;       // true once a gyro sample has been integrated
        ImuSample s;
        MagSample m;

        if (imu_b_port_.read(s) == RTT::NewData) {
            integrateSample(s, bias_b_, elapsed(s.stamp, last_b_));
            gyro_b_ = s.gyro;
            stepped = true;
        }

        if (imu_a_port_.read(s) == RTT::NewData) {
            double dt = elapsed(s.stamp, last_a_);
            // imu_b integrates as long as it is alive; then this is a correction only
            if (last_b_ > 0 && s.stamp - last_b_ < source_timeout_) {
                if (accelUsable(s.accel)) correct(s.stamp, &s.accel, 0, bias_b_, dt);
                // Both gyros measure the same rate, so their difference is the
                // difference of their biases.
                gyro_difference_ = gyro_difference_ + (dt / bias_transfer_time_) * (s.gyro - gyro_b_ - gyro_difference_);
                bias_a_ = bias_b_ + gyro_difference_;
            } else {
                integrateSample(s, bias_a_, dt);
                stepped = true;
            }
        }

        double newest_imu = last_a_ > last_b_ ? last_a_ : last_b_;
        bool b_in_use = last_b_ > 0 && newest_imu - last_b_ < source_timeout_;

        if (mag_port_.read(m) == RTT::NewData) {
            double dt = elapsed(m.stamp, last_mag_);
            if (norm(m.field) > 1e-6) correct(m.stamp, 0, &m.field, b_in_use ? bias_b_ : bias_a_, dt);
        }

        // a correction alone is not published: it goes out with the next gyro step
        if (!stepped) {
            pending_execution_ += now() - begin;
            return;
        }

        estimate_.stamp = newest_imu;
        estimate_.gyro_source = newest_imu > 0 ? (b_in_use ? 2 : 1) : 0;
        estimate_.gyro_bias = b_in_use ? bias_b_ : bias_a_;
        estimate_.attitude = q_;
        ++estimate_.updates;
        double end = now();
        estimate_port_.write(estimate_);

        stats_.addExecution(end - begin + pending_execution_);
        pending_execution_ = 0;
        if (stats_.tick(end)) status_port_.write(stats_.status);
    }
};

} // namespace imu_ahrs

#endif
