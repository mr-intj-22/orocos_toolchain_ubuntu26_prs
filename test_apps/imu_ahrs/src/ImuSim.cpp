// ImuSim: a simulated inertial measurement unit.
//
// At each period it samples the true body state and produces what a real
// sensor would: rate and specific force with bias, noise, limited range and
// quantisation, and optionally the magnetic field. The error model is set by
// properties, so two instances can stand for two different pieces of hardware.

#include <rtt/Port.hpp>
#include <rtt/Component.hpp>
#include <random>
#include <vector>

#include "common.hpp"

namespace imu_ahrs {

class ImuSim : public RTT::TaskContext {
    RTT::InputPort<BodyState> body_port_;
    RTT::OutputPort<ImuSample> sample_port_;
    RTT::OutputPort<CycleStatus> status_port_;

    // error model
    bool has_mag_;
    double gyro_noise_dps_, gyro_bias_walk_dps_, gyro_range_dps_;
    double accel_noise_, accel_range_g_;
    double mag_noise_ut_, mag_field_ut_, mag_inclination_deg_;
    int adc_bits_, seed_;
    std::vector<double> gyro_bias_dps_, accel_bias_, mag_bias_ut_;

    std::mt19937 rng_;
    std::normal_distribution<double> gauss_;
    Vector3 gyro_bias_, accel_bias_v_, mag_bias_v_, mag_world_;
    BodyState body_;
    ImuSample sample_;
    CycleStats stats_;

    static Vector3 fromProperty(const std::vector<double>& p)
    {
        return p.size() == 3 ? vec(p[0], p[1], p[2]) : vec(0, 0, 0);
    }
    Vector3 noise(double sigma) { return vec(sigma * gauss_(rng_), sigma * gauss_(rng_), sigma * gauss_(rng_)); }

    /** Clip to the measurement range and round to the resolution of the converter. */
    double digitise(double value, double range) const
    {
        if (value > range) value = range;
        if (value < -range) value = -range;
        double lsb = range / double(1 << (adc_bits_ - 1));
        return lsb * std::floor(value / lsb + 0.5);
    }
    Vector3 digitise(const Vector3& v, double range) const
    {
        return vec(digitise(v.x, range), digitise(v.y, range), digitise(v.z, range));
    }

public:
    ImuSim(const std::string& name)
        : RTT::TaskContext(name, PreOperational),
          body_port_("body_state"), sample_port_("sample"), status_port_("status"),
          has_mag_(false),
          gyro_noise_dps_(0.1), gyro_bias_walk_dps_(0.002), gyro_range_dps_(2000),
          accel_noise_(0.03), accel_range_g_(8),
          mag_noise_ut_(0.5), mag_field_ut_(48), mag_inclination_deg_(62),
          adc_bits_(16), seed_(1),
          gyro_bias_dps_(3, 0.0), accel_bias_(3, 0.0), mag_bias_ut_(3, 0.0),
          gauss_(0.0, 1.0)
    {
        ports()->addPort(body_port_).doc("True state of the body this unit is mounted on");
        ports()->addPort(sample_port_).doc("Measurements");
        ports()->addPort(status_port_).doc("Cycle timing, once per second");

        addProperty("has_mag", has_mag_).doc("True for a 9-axis unit with a magnetometer");
        addProperty("gyro_noise_dps", gyro_noise_dps_).doc("Gyro noise per sample, standard deviation [deg/s]");
        addProperty("gyro_bias_dps", gyro_bias_dps_).doc("Gyro bias at start, x y z [deg/s]");
        addProperty("gyro_bias_walk_dps", gyro_bias_walk_dps_).doc("Gyro bias random walk [deg/s per sqrt(s)]");
        addProperty("gyro_range_dps", gyro_range_dps_).doc("Gyro measurement range [deg/s]");
        addProperty("accel_noise", accel_noise_).doc("Accelerometer noise per sample, standard deviation [m/s^2]");
        addProperty("accel_bias", accel_bias_).doc("Accelerometer bias, x y z [m/s^2]");
        addProperty("accel_range_g", accel_range_g_).doc("Accelerometer measurement range [g]");
        addProperty("mag_noise_ut", mag_noise_ut_).doc("Magnetometer noise per sample, standard deviation [uT]");
        addProperty("mag_bias_ut", mag_bias_ut_).doc("Magnetometer offset left after calibration, x y z [uT]");
        addProperty("mag_field_ut", mag_field_ut_).doc("Strength of the earth's magnetic field [uT]");
        addProperty("mag_inclination_deg", mag_inclination_deg_).doc("Angle of the field below the horizon [deg]");
        addProperty("adc_bits", adc_bits_).doc("Resolution of the converters [bits]");
        addProperty("seed", seed_).doc("Seed of the noise generator");
        sample_ = ImuSample();
        body_ = BodyState();
        body_.attitude = identity();
    }

    bool configureHook()
    {
        if (getPeriod() <= 0) {
            RTT::log(RTT::Error) << getName() << " needs a periodic activity" << RTT::endlog();
            return false;
        }
        if (adc_bits_ < 2 || adc_bits_ > 30) {
            RTT::log(RTT::Error) << getName() << ": adc_bits must be between 2 and 30" << RTT::endlog();
            return false;
        }
        rng_.seed(seed_);
        gyro_bias_ = DEG * fromProperty(gyro_bias_dps_);
        accel_bias_v_ = fromProperty(accel_bias_);
        mag_bias_v_ = fromProperty(mag_bias_ut_);
        // field points north and down into the ground
        mag_world_ = vec(mag_field_ut_ * std::cos(mag_inclination_deg_ * DEG), 0,
                         -mag_field_ut_ * std::sin(mag_inclination_deg_ * DEG));
        sample_port_.setDataSample(sample_);
        status_port_.setDataSample(stats_.status);
        return true;
    }

    bool startHook()
    {
        stats_.start(this, 1.0 / getPeriod());
        return true;
    }

    void updateHook()
    {
        double t = now();
        body_port_.read(body_);   // keeps the last state if nothing new arrived

        // slowly wandering gyro bias
        gyro_bias_ = gyro_bias_ + noise(gyro_bias_walk_dps_ * DEG * std::sqrt(getPeriod()));

        sample_.stamp = t;
        ++sample_.seq;
        sample_.gyro = digitise(body_.rate + gyro_bias_ + noise(gyro_noise_dps_ * DEG),
                                gyro_range_dps_ * DEG);
        // at rest an accelerometer measures the reaction to gravity: 1 g upwards
        Vector3 force = rotateInverse(body_.attitude, vec(0, 0, GRAVITY));
        sample_.accel = digitise(force + accel_bias_v_ + noise(accel_noise_), accel_range_g_ * GRAVITY);
        sample_.has_mag = has_mag_;
        if (has_mag_)
            sample_.mag = rotateInverse(body_.attitude, mag_world_) + mag_bias_v_ + noise(mag_noise_ut_);
        sample_.true_gyro_bias = gyro_bias_;
        sample_port_.write(sample_);

        if (stats_.tick(t)) status_port_.write(stats_.status);
    }
};

} // namespace imu_ahrs

ORO_LIST_COMPONENT_TYPE(imu_ahrs::ImuSim)
