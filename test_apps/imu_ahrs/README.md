# IMU / AHRS test application

A small but complete Orocos application, used to exercise the toolchain on
Ubuntu 26.04 with something closer to a real system than unit tests: several
components at different rates, user-defined message types, a deployment
script, and a web page to watch and steer it.

Two simulated inertial measurement units of different hardware and a
magnetometer sit on one rigid body. Two attitude filters, Mahony and Madgwick,
each fuse the same samples into an attitude estimate. The page shows the true
attitude and both estimates side by side, and the arrow keys turn the body.

```
                 .--> imu_a  200 Hz --sample--.
                 |    consumer grade          |      .--> ahrs (Mahony) ----.
  body (truth) --+--> imu_b  800 Hz --sample--+------+                      +--> monitor --> http://localhost:8765
   1 kHz   ^     |    industrial grade        |      '--> madgwick ---------'    100 Hz
           |     '--> mag     50 Hz --sample--'       both run at 800 Hz             |
           |          delivered 20 ms late                                          |
           '--------------------------- rate_command (keyboard) --------------------'
```

![The page: true and estimated attitude, filter comparison, component rates, charts](docs/screenshot.png)

## What is in this folder

| Path | Content |
|---|---|
| `msgs/imu_ahrs_msgs.hpp` | Message types: `Vector3`, `Quaternion`, `RateCommand`, `BodyState`, `ImuSample`, `MagSample`, `AttitudeEstimate`, `CycleStatus`. typegen generates the typekit from this header. |
| `src/ImuSim.cpp` | Component `imu_ahrs::ImuSim`: a simulated IMU (gyro and accelerometer). Used twice, with different properties. |
| `src/MagSim.cpp` | Component `imu_ahrs::MagSim`: a simulated magnetometer that delivers its readings late. |
| `src/AhrsBase.hpp` | What both filters share: the three sensor inputs, the handling of their time stamps, failover between the IMUs. |
| `src/MahonyAhrs.cpp` | Component `imu_ahrs::MahonyAhrs`. |
| `src/MadgwickAhrs.cpp` | Component `imu_ahrs::MadgwickAhrs`. |
| `src/BodySim.cpp` | Component `imu_ahrs::BodySim`: the true motion of the body. Not part of the system under test. |
| `src/WebMonitor.cpp` | Component `imu_ahrs::WebMonitor`: HTTP server for the page, bridge for the keyboard. |
| `src/common.hpp` | Vector and quaternion helpers, cycle timing statistics. |
| `deploy/imu_ahrs.ops` | Deployment in one process: components, activities, the error model of each sensor, connections. |
| `deploy/corba_sensors.ops`, `deploy/corba_fusion.ops` | Deployment in two processes that talk over CORBA. |
| `web/index.html` | The page. No external files; works offline. |
| `run.sh`, `run_corba.sh`, `test.sh` | Start the application in one process, or in two over CORBA; test either without a browser. |
| `docs/screenshot.png` | The page, as shown above. |

## The sensors

**imu_a** and **imu_b** are two instances of the same component with
different error models, and **mag** is a separate magnetometer, all set in
`deploy/imu_ahrs.ops`. The numbers are typical orders of magnitude for such
devices, not the data sheet of a particular part.

| | imu_a | imu_b | mag |
|---|---|---|---|
| Rate | 200 Hz | 800 Hz | 50 Hz |
| Measures | rate, specific force | rate, specific force | magnetic field |
| Gyro noise per sample | 0.15 °/s | 0.04 °/s | |
| Gyro bias | about 1.4 °/s, wandering | about 0.2 °/s, wandering slowly | |
| Gyro range, 16 bit | ±2000 °/s | ±500 °/s | |
| Accelerometer noise / bias | 0.04 / about 0.2 m/s² | 0.015 / about 0.04 m/s² | |
| Field noise / offset | | | 0.6 / about 1 µT |
| Delivery | at once | at once | one period (20 ms) after the measurement |

Every sample carries the time of its measurement. The three sensors are not
synchronised.

## The filters

Both filters are built on `AhrsBase` and differ only in how they turn a
measurement into a correction:

- **Mahony** (`ahrs`): the correction is proportional to the error (gain
  `kp`), its integral estimates the gyro bias (gain `ki`). The estimate
  approaches the truth exponentially.
- **Madgwick** (`madgwick`): the correction follows the gradient of the error
  at a constant speed (gain `beta`), whatever the size of the error; `zeta`
  does the same for the gyro bias.

They have no period of their own. They make one step, and publish one
estimate, for every sample of the gyro that drives the integration: 800 Hz on
imu_b, 200 Hz when imu_a has taken over. Readings of the other sensors do not
produce an output of their own; they are folded in as corrections and show in
the estimate of the next gyro step. Common to both:

- The gyro of imu_b drives the integration; its accelerometer corrects roll
  and pitch at 800 Hz. The accelerometer of imu_a adds a correction at 200 Hz.
  The magnetometer is the only source of heading.
- If imu_b stops, imu_a takes over the integration. While both run, the
  difference of the two gyros gives the bias of imu_a relative to imu_b, so
  the filter does not have to learn it again. If the magnetometer stops, the
  filters keep running and the heading drifts slowly.
- The gyro bias estimate is limited (`bias_limit_dps`), so that a large
  attitude error is not taken for a large bias.

### Time stamps

A correction compares a reading with the estimate, and the two can be from
different moments. A magnetometer reading is 20 to 40 ms old when it arrives;
at 180 °/s the body has turned 4° to 7° in that time. A sample of imu_a falls
between two samples of imu_b. So the filters

1. keep a short history of how the body turned (128 gyro steps, 160 ms),
2. compare each reading with the attitude at the time of its stamp:
   interpolated in that history, or extrapolated with the last rate if the
   reading is newer than the estimate,
3. apply the resulting correction, which is a rotation in the world frame, to
   the present estimate,
4. weight each correction with the time since the previous reading of the same
   sensor, so the influence of a sensor does not depend on its rate.

The property `use_timestamps` (button "Ignore time stamps" on the page)
switches step 2 off. In a steady turn at 180 °/s the mean error then rises
from about 0.7° to 3.6° (Mahony) and from 1.1° to 4.2° (Madgwick).

### Mahony versus Madgwick

Measured by `test.sh` on the same samples, default gains (`kp` 1, `ki` 0.05;
`beta` 0.1, `zeta` 0.01), one run; other runs differ by a few tenths:

| Situation | Mahony | Madgwick |
|---|---|---|
| Level and still | 1.28° | 1.37° |
| Worst while turning at 60 °/s in yaw / pitch / roll | 1.5° / 2.3° / 2.0° | 2.5° / 3.2° / 2.3° |
| Worst while tumbling at 180 °/s | 2.56° | 3.00° |
| Time to come back below 3° after being knocked off by 40° | 1.2 s | 3.1 s |
| On imu_a alone, 8 s after a turn | 4.0° | 2.7° |
| Mean in a turn at 180 °/s | 0.73° | 1.12° |
| Same, time stamps ignored | 3.65° | 4.16° |
| Computing time per update, including port access | 14.3 µs | 14.6 µs |

What this shows, for these sensors and these gains only: the two filters are
close. Mahony follows a little better while turning and recovers faster from
a large error, because its correction grows with the error while Madgwick's
has a fixed speed. Neither result says much about other gains: `kp` and
`beta` are not on the same scale, and no attempt was made to tune them
against each other. The error at rest is not a defect of either filter: the
accelerometer and magnetometer offsets of the simulated sensors tilt the
references by that much, as they would on real hardware without calibration.

## Build

The toolchain has to be built with `-DBUILD_OROGEN=ON` (typegen generates the
typekit) and its environment has to be set (`source <prefix>/env.sh`, and the
`RUBYLIB` / gem settings oroGen needs; see the top-level README).

```sh
mkdir build && cd build
cmake .. -DCMAKE_INSTALL_PREFIX=<prefix>
make install
```

## Run

```sh
./run.sh            # then open http://localhost:8765/
./run.sh 9000       # another port
```

The server listens on 127.0.0.1 only.

| Key | Effect |
|---|---|
| `↑` `↓` | pitch: nose up / down |
| `←` `→` | yaw: turn left / right |
| `Q` `E` | roll: left / right |
| `Shift` | three times faster (180 °/s instead of 60 °/s) |
| `Space` | turn the body back to level |

The page shows:

- a 3D view with the true body (solid) and both estimates (outlines) on top
  of each other;
- roll, pitch and yaw, true and estimated by each filter, and the angle
  between each estimate and the truth;
- a comparison of the filters: error now, mean and worst over the last 20
  seconds, error of the gyro bias estimate, computing time;
- for every component the target rate, the **measured** rate (cycles counted
  by the component itself over the last second), the worst deviation from its
  period in that second, and the scheduler its thread really got;
- the last 20 seconds of roll, pitch, yaw and error;
- buttons to level the body, knock both estimates off by 40° to watch them
  converge, reset the filters, stop and start each sensor, ignore the time
  stamps, and change the gains.

The components can also be inspected in the usual way, for example with the
TaskBrowser: the generated typekit makes the message types readable there.

## Over CORBA

```sh
./run_corba.sh      # then open http://localhost:8765/, as before
```

The same components, split over two processes:

```
  process imu_sensors                  |  process imu_fusion
                .--> imu_a (200 Hz) ---|--.
  body (1 kHz) -+--> imu_b (800 Hz) ---|--+--> ahrs, madgwick --> monitor --> page
       ^        '--> mag   (50 Hz)  ---|--'                          |
       '-------------------------------|------ rate_command ---------'
```

`run_corba.sh` starts a private naming service (omniNames, port 2811), then
`deployer-corba` twice. The sensor process registers its components with the
naming service; the fusion process finds them by name and loads them as
proxies. What crosses the process boundary through the ORB:

- every sample of both IMUs and the magnetometer, to both filters and the
  monitor, and the body state and the cycle statistics to the monitor: about
  4000 messages per second, converted by the CORBA transport of the typekit
  that typegen generated from the message header;
- the rate command from the keyboard, the other way;
- remote calls from the monitor: the operation `body.level()`, and starting
  and stopping the sensors from the buttons on the page.

Nothing in the components knows about it; only the deployment differs. The
sample time stamps come from the monotonic clock, which both processes share,
so the filters handle the transport delay like any other age of a reading.

CORBA is not a real-time transport: the ORB allocates memory and uses its own
threads. The sensors still run at their rates under `SCHED_FIFO`; the path
between the processes has no timing guarantee.

## Real-time

The deployment asks for `SCHED_FIFO` for body (priority 90), both IMUs (80),
the magnetometer (75) and the filters (70). The update hooks of these
components do not allocate, lock or do I/O; the web server runs in its own
non-real-time thread and gets its data from a snapshot.

A normal user is not allowed to use `SCHED_FIFO` unless `ulimit -r` permits
it. RTT then falls back to the normal scheduler with a warning, and the page
says so. To allow it, for example:

```sh
echo "$USER - rtprio 95" | sudo tee /etc/security/limits.d/90-orocos-rt.conf   # then log in again
```

or, for the current shell only and without changing any file:

```sh
sudo prlimit --pid $$ --rtprio=95:95
```

## Test

```sh
./test.sh           # needs python3; uses port 8766
./test.sh 8766 corba  # the same checks on the two-process deployment
```

`test.sh` starts the application and drives it through the same HTTP
interface as the page: 56 checks on the rates, tracking by both filters while
the body turns on each axis and tumbles at 180 °/s, convergence after the
estimates are knocked off, losing and regaining each IMU and the
magnetometer, the effect of the time stamps, levelling, changing gains and
resetting. It ends with the comparison table above.

Measured on Ubuntu 26.04 under WSL2 with `SCHED_FIFO`: 56 of 56 checks pass
in three consecutive runs; imu_a 200.0 Hz, imu_b 800.0 Hz, mag 50.0 Hz, body
1000.0 Hz, both filters 800.0 Hz (200.0 Hz on imu_a alone). The worst jitter per second is still up to about 1.3 ms: WSL2 is a
virtual machine on a kernel without real-time preemption, so the scheduler
class alone does not buy determinism there. On a PREEMPT_RT kernel on real
hardware the figure should be far lower; that has not been measured. This
version has not been run without real-time permission; the previous one
behaved the same with the normal scheduler.

Over CORBA, same machine, with `SCHED_FIFO`: 57 of 57 checks pass in two
consecutive runs (the 56 above, plus one that the sensors and the filters
really are two processes). Rates and errors are the same as in one process
within run-to-run variation; for example both filters at 800.0 Hz, mean error
in a turn at 180 °/s 0.73° (Mahony) and 1.06° (Madgwick).
