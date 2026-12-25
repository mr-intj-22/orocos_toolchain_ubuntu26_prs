#ifndef IMU_AHRS_MSGS_HPP
#define IMU_AHRS_MSGS_HPP

// Message types of the IMU / AHRS test application.
//
// typegen reads this header and generates the RTT typekit for these structs,
// so that they can travel over data ports, be inspected in the TaskBrowser and
// be sent over CORBA. Keep the structs plain: public data members only.
//
// Frames: the world frame has x north, y west, z up. The body frame has x
// forward, y left, z up. An attitude is the rotation from body to world.

namespace imu_ahrs {

    struct Vector3 {
        double x;
        double y;
        double z;
    };

    /** Unit quaternion, scalar first. */
    struct Quaternion {
        double w;
        double x;
        double y;
        double z;
    };

    /** Angular rate the body is asked to turn with, in the body frame [rad/s]. */
    struct RateCommand {
        Vector3 rate;
    };

    /** True state of the simulated body. */
    struct BodyState {
        double stamp;          ///< monotonic time [s]
        Quaternion attitude;   ///< body to world
        Vector3 rate;          ///< angular rate in the body frame [rad/s]
    };

    /** One measurement of a simulated inertial measurement unit. */
    struct ImuSample {
        double stamp;             ///< time of the measurement [s]
        int seq;                  ///< sample counter
        Vector3 gyro;             ///< angular rate [rad/s]
        Vector3 accel;            ///< specific force [m/s^2]
        Vector3 true_gyro_bias;   ///< simulation truth, for display only [rad/s]
    };

    /** One measurement of a simulated magnetometer. */
    struct MagSample {
        double stamp;             ///< time of the measurement [s]; the sample is delivered later
        int seq;                  ///< sample counter
        Vector3 field;            ///< magnetic field in the body frame [uT]
    };

    /** Output of the attitude and heading reference system. */
    struct AttitudeEstimate {
        double stamp;           ///< stamp of the newest measurement used [s]
        Quaternion attitude;    ///< estimated body to world rotation
        Vector3 gyro_bias;      ///< estimated bias of the gyro in use [rad/s]
        int gyro_source;        ///< 0: none yet, 1: imu_a, 2: imu_b
        int updates;            ///< number of filter updates so far
    };

    /** Timing of a component, published once per second. */
    struct CycleStatus {
        double stamp;           ///< [s]
        double nominal_hz;      ///< rate the component is meant to run at
        double measured_hz;     ///< cycles counted in the last second
        double max_jitter_us;   ///< largest deviation from the nominal period [us]
        double mean_exec_us;    ///< mean computing time of one cycle [us]; 0 if not measured
        int scheduler;          ///< 0: SCHED_OTHER, 1: SCHED_FIFO, 2: SCHED_RR
        int priority;
    };
}

#endif
