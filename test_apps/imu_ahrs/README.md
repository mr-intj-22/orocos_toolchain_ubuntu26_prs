# IMU / AHRS test application

A small but complete Orocos application, used to exercise the toolchain on
Ubuntu 26.04 with something closer to a real system than unit tests: several
components at different rates, user-defined message types, a deployment
script, and a web page to watch and steer it.

Two simulated inertial measurement units of different hardware sit on one
rigid body. A Mahony filter fuses them into an attitude estimate. The page
shows the true and the estimated attitude side by side, and the arrow keys
turn the body.

```
            rate_command                         (keyboard, from the page)
      .--------------------------------------------------------------.
      v                                                              |
  +--------+  state   +-------------------+  sample                  |
  |  body  |----+---->| imu_a  200 Hz     |-----.                    |
  | 1 kHz  |    |     | 9-axis, consumer  |     |    +----------+  estimate  +---------+
  | (truth)|    |     +-------------------+     +--->|   ahrs   |----------->| monitor |--> http://localhost:8765
  +--------+    |     +-------------------+     |    | (Mahony) |            | 100 Hz  |
                '---->| imu_b  800 Hz     |-----'    +----------+            +---------+
                      | 6-axis, industrial|  sample   runs on every sample
                      +-------------------+
```

![The page: true and estimated attitude, component rates, charts](docs/screenshot.png)

## What is in this folder

| Path | Content |
|---|---|
| `msgs/imu_ahrs_msgs.hpp` | Message types: `Vector3`, `Quaternion`, `RateCommand`, `BodyState`, `ImuSample`, `AttitudeEstimate`, `CycleStatus`. typegen generates the typekit from this header. |
| `src/ImuSim.cpp` | Component `imu_ahrs::ImuSim`: a simulated IMU. Used twice, with different properties. |
| `src/MahonyAhrs.cpp` | Component `imu_ahrs::MahonyAhrs`: the attitude filter. |
| `src/BodySim.cpp` | Component `imu_ahrs::BodySim`: the true motion of the body. Not part of the system under test. |
| `src/WebMonitor.cpp` | Component `imu_ahrs::WebMonitor`: HTTP server for the page, bridge for the keyboard. |
| `src/common.hpp` | Vector and quaternion helpers, cycle timing statistics. |
| `deploy/imu_ahrs.ops` | Deployment: components, activities, the error model of each IMU, connections. |
| `web/index.html` | The page. No external files; works offline. |
| `run.sh`, `test.sh` | Start the application; test it without a browser. |
| `docs/screenshot.png` | The page, as shown above. |

## The three components under test

**imu_a** and **imu_b** are two instances of the same component with
different error models, set in `deploy/imu_ahrs.ops`. The numbers are typical
orders of magnitude for the two classes of device, not the data sheet of a
particular part.

| | imu_a | imu_b |
|---|---|---|
| Rate | 200 Hz | 800 Hz |
| Sensors | gyro, accelerometer, magnetometer | gyro, accelerometer |
| Gyro noise per sample | 0.15 °/s | 0.04 °/s |
| Gyro bias | about 1.4 °/s, wandering | about 0.2 °/s, wandering slowly |
| Gyro range, 16 bit | ±2000 °/s | ±500 °/s |
| Accelerometer noise / bias | 0.04 / about 0.2 m/s² | 0.015 / about 0.04 m/s² |
| Magnetometer | 0.6 µT noise, about 1 µT offset | none |

**ahrs** is a Mahony complementary filter. It has no period: it runs
whenever a sample arrives.

- The gyro of imu_b drives the integration; its accelerometer corrects roll
  and pitch at 800 Hz.
- Each sample of imu_a adds a correction from its accelerometer and its
  magnetometer. The magnetometer is the only source of heading.
- If one unit stops, the other takes over. While both run, the difference of
  the two gyros gives the bias of imu_a relative to imu_b, so the filter does
  not have to learn it again when it falls back to imu_a. On imu_b alone
  there is no heading reference and the heading drifts slowly.

Expect an error of 1° to 2° at rest. It is not a defect of the filter: the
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

- a 3D view with the true body (solid) and the estimate (outline) on top of
  each other;
- roll, pitch and yaw, true and estimated, their difference, and the angle
  between the two attitudes;
- for every component the target rate, the **measured** rate (cycles counted
  by the component itself over the last second), the worst deviation from its
  period in that second, and the scheduler its thread really got;
- the last 20 seconds of roll, pitch, yaw and error;
- buttons to level the body, knock the estimate off by 40° to watch it
  converge, reset the filter, stop and start each IMU, and change the gains.

The components can also be inspected in the usual way, for example with the
TaskBrowser: the generated typekit makes the message types readable there.

## Real-time

The deployment asks for `SCHED_FIFO` for body (priority 90), both IMUs (80)
and the filter (70). The update hooks of these components do not allocate,
lock or do I/O; the web server runs in its own non-real-time thread and gets
its data from a snapshot.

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
```

`test.sh` starts the application and drives it through the same HTTP
interface as the page: 30 checks on the rates, tracking while the body turns
on each axis and tumbles at 180 °/s, convergence after the estimate is knocked
off, losing and regaining each IMU, levelling, changing gains and resetting.

Measured on Ubuntu 26.04 under WSL2, without real-time permission (normal
scheduler): 30 of 30 checks pass in four consecutive runs; imu_a 200.0 Hz,
imu_b 800.0 Hz, body 1000.0 Hz; worst jitter per second between 0.1 and
1.3 ms; attitude error about 1.5° at rest and up to about 2.5° while turning
or tumbling at 180 °/s.

With real-time permission the threads do run under `SCHED_FIFO` at the
priorities asked for, and the 30 checks pass as well. The worst jitter over
20 seconds was still 1.2 to 2.6 ms: WSL2 is a virtual machine on a kernel
without real-time preemption, so the scheduler class alone does not buy
determinism there. On a PREEMPT_RT kernel on real hardware the figure should
be far lower; that has not been measured.
