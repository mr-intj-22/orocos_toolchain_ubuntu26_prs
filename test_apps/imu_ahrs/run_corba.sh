#!/bin/bash
# Start the IMU / AHRS test application as two processes that talk over CORBA:
#   imu_sensors   body, imu_a, imu_b, mag        (deploy/corba_sensors.ops)
#   imu_fusion    ahrs, madgwick, monitor        (deploy/corba_fusion.ops)
# plus a private CORBA naming service (omniNames) through which they find
# each other.
#
#   run_corba.sh [port]      default port of the page: 8765
#
# Needs the toolchain environment like run.sh, built with CORBA (omniORB), and
# omniNames. Everything is kept in the current directory: names/, sensors/,
# fusion/ with the logs. IMU_AHRS_NAMES_PORT sets the port of the naming
# service (default 2811). Stop with Ctrl-C, or with TERM when it runs in the
# background.

here=$(cd "$(dirname "$0")" && pwd)
work=$PWD
target=${OROCOS_TARGET:-gnulinux}
export IMU_AHRS_PORT=${1:-${IMU_AHRS_PORT:-8765}}
export IMU_AHRS_WEB_ROOT=${IMU_AHRS_WEB_ROOT:-$here/web}
names_port=${IMU_AHRS_NAMES_PORT:-2811}
pids=()

cleanup() {
  trap - INT TERM EXIT
  # fusion first: it holds the connections to the sensors
  for ((i = ${#pids[@]} - 1; i >= 0; i--)); do kill -INT "${pids[$i]}" 2>/dev/null; sleep 0.5; done
  sleep 1
  for p in "${pids[@]}"; do kill -KILL "$p" 2>/dev/null; done
  wait 2>/dev/null
}
trap cleanup EXIT
trap 'exit 130' INT TERM

fail() { echo "error: $1" >&2; exit 1; }

# ---- naming service, with its own data directory and port
mkdir -p "$work/names" "$work/sensors" "$work/fusion"
# omniNames wants -start only the first time it uses a data directory
if ls "$work/names"/omninames-* > /dev/null 2>&1; then start=(); else start=(-start "$names_port"); fi
printf 'InitRef = NameService=corbaname::127.0.0.1:%s\n' "$names_port" > "$work/omniORB.cfg"
export OMNIORB_CONFIG=$work/omniORB.cfg
omniNames "${start[@]}" -datadir "$work/names" -errlog "$work/names/omninames.log" \
  -ORBendPoint "giop:tcp:127.0.0.1:$names_port" > /dev/null 2>&1 &
pids+=($!)
registered() { nameclt list TaskContexts 2>/dev/null | grep -q "^$1\b"; }   # RTT registers under TaskContexts/
for _ in $(seq 50); do nameclt list > /dev/null 2>&1 && break; sleep 0.1; done
nameclt list > /dev/null 2>&1 || fail "the naming service did not start (see $work/names/omninames.log)"

# ---- process 1: body and sensors
( cd "$work/sensors" && exec deployer-corba-$target --DeployerName imu_sensors \
    -s "$here/deploy/corba_sensors.ops" > "$work/sensors/deployer.log" 2>&1 < /dev/null ) &
pids+=($!)
for _ in $(seq 100); do registered mag && registered body && break; sleep 0.1; done
registered mag && registered body || fail "the sensor process did not register its components (see $work/sensors/deployer.log)"

# ---- process 2: filters and monitor
( cd "$work/fusion" && exec deployer-corba-$target --DeployerName imu_fusion \
    -s "$here/deploy/corba_fusion.ops" > "$work/fusion/deployer.log" 2>&1 < /dev/null ) &
pids+=($!)

echo "IMU / AHRS test application over CORBA: http://localhost:$IMU_AHRS_PORT/   (Ctrl-C stops it)"
echo "  processes: omniNames ${pids[0]}, imu_sensors ${pids[1]}, imu_fusion ${pids[2]}; logs in $work"
if [ "$(ulimit -r)" = 0 ] && [ "$(id -u)" != 0 ]; then
  echo "note: this user may not use the real-time scheduler (ulimit -r is 0);"
  echo "      the components will run with the normal scheduler. See README.md."
fi
# stay until one of the processes ends or a signal arrives
wait -n "${pids[@]}"
