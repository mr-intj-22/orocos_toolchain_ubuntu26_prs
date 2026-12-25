// MagSim: a simulated three-axis magnetometer.
//
// At each period it measures the earth's magnetic field in the body frame,
// with an offset and noise. Like a real magnetometer on a slow bus it does
// not deliver a reading at once: the reading goes out a number of periods
// after it was taken, and carries the time it was taken as its stamp. Whoever
// uses it has to take that age into account.

#include <rtt/Port.hpp>
#include <rtt/Component.hpp>
#include <random>
#include <vector>

#include "common.hpp"

namespace imu_ahrs {

class MagSim : public RTT::TaskContext {
    RTT::InputPort<BodyState> body_port_;
    RTT::OutputPort<MagSample> sample_port_;
    RTT::OutputPort<CycleStatus> status_port_;

    double noise_ut_, field_ut_, inclination_deg_;
    int delay_periods_, seed_;
    std::vector<double> bias_ut_;

    enum { PIPELINE = 16 };
    MagSample pipeline_[PIPELINE];      // readings on their way out
    int taken_;                         // number of readings taken

    std::mt19937 rng_;
    std::normal_distribution<double> gauss_;
    Vector3 bias_, field_world_;
    BodyState body_;
    CycleStats stats_;

public:
    MagSim(const std::string& name)
        : RTT::TaskContext(name, PreOperational),
          body_port_("body_state"), sample_port_("sample"), status_port_("status"),
          noise_ut_(0.5), field_ut_(48), inclination_deg_(62), delay_periods_(1), seed_(1),
          bias_ut_(3, 0.0), taken_(0), gauss_(0.0, 1.0)
    {
        ports()->addPort(body_port_).doc("True state of the body the sensor is mounted on");
        ports()->addPort(sample_port_).doc("Measurements");
        ports()->addPort(status_port_).doc("Cycle timing, once per second");

        addProperty("noise_ut", noise_ut_).doc("Noise per sample, standard deviation [uT]");
        addProperty("bias_ut", bias_ut_).doc("Offset left after calibration, x y z [uT]");
        addProperty("field_ut", field_ut_).doc("Strength of the earth's magnetic field [uT]");
        addProperty("inclination_deg", inclination_deg_).doc("Angle of the field below the horizon [deg]");
        addProperty("delay_periods", delay_periods_).doc("A reading is delivered this many periods after it was taken (0 to 15)");
        addProperty("seed", seed_).doc("Seed of the noise generator");
        body_ = BodyState();
        body_.attitude = identity();
        for (int i = 0; i < PIPELINE; ++i) pipeline_[i] = MagSample();
    }

    bool configureHook()
    {
        if (getPeriod() <= 0) {
            RTT::log(RTT::Error) << getName() << " needs a periodic activity" << RTT::endlog();
            return false;
        }
        if (delay_periods_ < 0 || delay_periods_ >= PIPELINE) {
            RTT::log(RTT::Error) << getName() << ": delay_periods must be between 0 and " << PIPELINE - 1 << RTT::endlog();
            return false;
        }
        rng_.seed(seed_);
        bias_ = bias_ut_.size() == 3 ? vec(bias_ut_[0], bias_ut_[1], bias_ut_[2]) : vec(0, 0, 0);
        // the field points north and down into the ground
        field_world_ = vec(field_ut_ * std::cos(inclination_deg_ * DEG), 0, -field_ut_ * std::sin(inclination_deg_ * DEG));
        sample_port_.setDataSample(pipeline_[0]);
        status_port_.setDataSample(stats_.status);
        return true;
    }

    bool startHook()
    {
        taken_ = 0;
        stats_.start(this, 1.0 / getPeriod());
        return true;
    }

    void updateHook()
    {
        double t = now();
        body_port_.read(body_);   // keeps the last state if nothing new arrived

        MagSample& reading = pipeline_[taken_ % PIPELINE];
        reading.stamp = t;
        reading.seq = taken_ + 1;
        reading.field = rotateInverse(body_.attitude, field_world_) + bias_
                        + vec(noise_ut_ * gauss_(rng_), noise_ut_ * gauss_(rng_), noise_ut_ * gauss_(rng_));
        ++taken_;

        if (taken_ > delay_periods_)
            sample_port_.write(pipeline_[(taken_ - 1 - delay_periods_) % PIPELINE]);

        if (stats_.tick(t)) status_port_.write(stats_.status);
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::MagSim)
