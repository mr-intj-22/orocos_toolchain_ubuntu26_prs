// BodySim: the true motion of the rigid body that carries both IMUs.
//
// It turns with the commanded body rate (smoothed by a first-order lag) and
// publishes its true attitude and rate. It is the "world" the simulated
// sensors measure; it is not part of the system under test.

#include <rtt/Port.hpp>
#include <rtt/Component.hpp>
#include <atomic>

#include "common.hpp"

namespace imu_ahrs {

class BodySim : public RTT::TaskContext {
    RTT::InputPort<RateCommand> command_port_;
    RTT::OutputPort<BodyState> state_port_;
    RTT::OutputPort<CycleStatus> status_port_;

    double rate_lag_, max_rate_dps_, command_timeout_;

    BodyState state_;
    Vector3 commanded_;
    double command_stamp_, last_;
    std::atomic<bool> level_request_;
    bool levelling_;
    CycleStats stats_;

public:
    BodySim(const std::string& name)
        : RTT::TaskContext(name, PreOperational),
          command_port_("rate_command"), state_port_("state"), status_port_("status"),
          rate_lag_(0.12), max_rate_dps_(360), command_timeout_(0.5),
          command_stamp_(0), last_(0), level_request_(false), levelling_(false)
    {
        ports()->addPort(command_port_).doc("Body rate to turn with [rad/s]");
        ports()->addPort(state_port_).doc("True attitude and rate");
        ports()->addPort(status_port_).doc("Cycle timing, once per second");
        addProperty("rate_lag", rate_lag_).doc("Time constant with which the rate follows the command [s]");
        addProperty("max_rate_dps", max_rate_dps_).doc("Limit of the rate per axis [deg/s]");
        addProperty("command_timeout", command_timeout_).doc("Stop turning when no command arrived for this long [s]");
        addOperation("level", &BodySim::level, this, RTT::ClientThread)
            .doc("Turn the body back to the level, north-facing attitude");
        state_ = BodyState();
        state_.attitude = identity();
        commanded_ = vec(0, 0, 0);
    }

    void level() { level_request_ = true; }

    bool configureHook()
    {
        if (getPeriod() <= 0) {
            RTT::log(RTT::Error) << getName() << " needs a periodic activity" << RTT::endlog();
            return false;
        }
        state_port_.setDataSample(state_);
        status_port_.setDataSample(stats_.status);
        return true;
    }

    bool startHook()
    {
        last_ = 0;
        stats_.start(this, 1.0 / getPeriod());
        return true;
    }

    void updateHook()
    {
        double t = now();
        double dt = last_ > 0 ? t - last_ : getPeriod();
        if (dt > 0.05) dt = 0.05;
        last_ = t;

        RateCommand cmd;
        if (command_port_.read(cmd) == RTT::NewData) {
            commanded_ = cmd.rate;
            command_stamp_ = t;
        }
        Vector3 target = (t - command_stamp_ < command_timeout_) ? commanded_ : vec(0, 0, 0);
        double limit = max_rate_dps_ * DEG;
        target.x = std::fmax(-limit, std::fmin(limit, target.x));
        target.y = std::fmax(-limit, std::fmin(limit, target.y));
        target.z = std::fmax(-limit, std::fmin(limit, target.z));

        // Levelling is a motion like any other, so that the sensors see it:
        // turn towards the level attitude, slower as it gets close. A new
        // command from the keyboard ends it.
        if (level_request_.exchange(false)) levelling_ = true;
        if (norm(target) > 0) levelling_ = false;
        if (levelling_) {
            Quaternion q = state_.attitude.w < 0 ? quat(-state_.attitude.w, -state_.attitude.x, -state_.attitude.y, -state_.attitude.z)
                                                 : state_.attitude;
            double half = std::acos(q.w > 1 ? 1 : q.w), sine = std::sin(half);
            Vector3 to_level = sine > 1e-9 ? (-2.0 * half / sine) * vec(q.x, q.y, q.z) : vec(0, 0, 0);   // body frame [rad]
            double angle = norm(to_level), speed = std::fmin(180 * DEG, 4.0 * angle);
            // done only when it has arrived and come to rest; on the way the
            // body may swing through the level attitude
            if (angle < 0.02 * DEG && norm(state_.rate) < 0.5 * DEG) levelling_ = false;
            else if (angle > 1e-9) target = (speed / angle) * to_level;
        }

        double blend = rate_lag_ > 0 ? 1.0 - std::exp(-dt / rate_lag_) : 1.0;
        state_.rate = state_.rate + blend * (target - state_.rate);
        state_.attitude = integrate(state_.attitude, state_.rate, dt);
        state_.stamp = t;
        state_port_.write(state_);

        if (stats_.tick(t)) status_port_.write(stats_.status);
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::BodySim)
