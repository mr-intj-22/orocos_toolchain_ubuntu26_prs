#!/bin/bash
# Start the IMU / AHRS test application and serve its page on localhost.
#
#   run.sh [port]            default port: 8765, then open http://localhost:8765/
#
# Needs the toolchain environment (deployer-gnulinux in PATH, RTT_COMPONENT_PATH
# containing the prefix this package was installed to). Stop with Ctrl-C.

here=$(cd "$(dirname "$0")" && pwd)
export IMU_AHRS_PORT=${1:-${IMU_AHRS_PORT:-8765}}
export IMU_AHRS_WEB_ROOT=${IMU_AHRS_WEB_ROOT:-$here/web}
echo "IMU / AHRS test application: http://localhost:$IMU_AHRS_PORT/   (Ctrl-C stops it)"
if [ "$(ulimit -r)" = 0 ] && [ "$(id -u)" != 0 ]; then
  echo "note: this user may not use the real-time scheduler (ulimit -r is 0);"
  echo "      the components will run with the normal scheduler. See README.md."
fi
exec deployer-${OROCOS_TARGET:-gnulinux} -s "$here/deploy/imu_ahrs.ops" < /dev/null
