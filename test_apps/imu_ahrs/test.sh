#!/bin/bash
# Headless test of the IMU / AHRS application: starts it, drives the body
# through the same HTTP interface the web page uses and checks the result.
#
#   test.sh [port]           default port: 8766
#
# Needs the toolchain environment, like run.sh, plus python3. Prints one line
# per check and a SUMMARY line; the exit code is the number of failed checks.

here=$(cd "$(dirname "$0")" && pwd)
port=${1:-8766}
work=$(mktemp -d)
( cd "$work" && exec "$here/run.sh" "$port" > "$work/app.log" 2>&1 ) &
pid=$!
trap 'kill -INT $pid 2>/dev/null; sleep 1; kill -KILL $pid 2>/dev/null; wait $pid 2>/dev/null' EXIT

python3 - "$port" "$work" <<'PY'
import json, sys, time, urllib.request

port, work = sys.argv[1], sys.argv[2]
base = "http://127.0.0.1:%s" % port
passed = failed = 0

def check(ok, what):
    global passed, failed
    if ok: passed += 1
    else: failed += 1
    print(("PASS  " if ok else "FAIL  ") + what, flush=True)

def get(path):
    return urllib.request.urlopen(base + path, timeout=3).read().decode()

def state(rate=None):
    query = "" if rate is None else "?wx=%.4f&wy=%.4f&wz=%.4f" % tuple(rate)
    return json.loads(get("/state" + query))

def do(action):
    return get("/do?a=" + action)

def turn(rate, seconds):
    """Hold a body rate [rad/s], like a held key; return the largest error seen [deg]."""
    worst, end = 0.0, time.time() + seconds
    while time.time() < end:
        worst = max(worst, state(rate)["error_deg"])
        time.sleep(0.03)
    return worst

def settle(seconds):
    time.sleep(seconds)
    return state()

s = None
for _ in range(100):                       # wait for the server
    try:
        s = state(); break
    except Exception:
        time.sleep(0.1)
check(s is not None, "application started and answers on %s/state" % base)
if s is None:
    print("SUMMARY %d passed, %d failed" % (passed, failed)); sys.exit(1)

print("== page")
check("IMU / AHRS test application" in get("/"), "the page is served")

print("== rates and scheduler")
s = settle(2.5)                            # timing is published once per second
t = s["timing"]
check(abs(t["imu_a"]["hz"] - 200) < 4, "imu_a runs at 200 Hz (measured %.1f)" % t["imu_a"]["hz"])
check(abs(t["imu_b"]["hz"] - 800) < 16, "imu_b runs at 800 Hz (measured %.1f)" % t["imu_b"]["hz"])
check(abs(t["body"]["hz"] - 1000) < 20, "body runs at 1 kHz (measured %.1f)" % t["body"]["hz"])
check(t["ahrs"]["hz"] > 780, "ahrs updates on every sample (%.0f per second)" % t["ahrs"]["hz"])
realtime = all(t[k]["scheduler"] > 0 for k in ("body", "imu_a", "imu_b", "ahrs"))
print("INFO  scheduler: %s; worst jitter imu_a %.0f us, imu_b %.0f us" % (
    "real-time (SCHED_FIFO)" if realtime else "normal (no permission for real-time)",
    t["imu_a"]["jitter_us"], t["imu_b"]["jitter_us"]), flush=True)
check(s["imu_a"]["has_mag"] and not s["imu_b"]["has_mag"], "imu_a is 9-axis, imu_b is 6-axis")
check(s["estimate"]["gyro_source"] == 2, "the filter integrates the gyro of imu_b")

print("== at rest")
check(s["error_deg"] < 3, "level and still: attitude error %.2f deg" % s["error_deg"])

print("== rotating the body")
R = 1.0472                                  # 60 deg/s
worst = turn((0, 0, R), 2.0)                # yaw left
s = state()
check(60 < s["truth"]["rpy"][2] < 150, "yaw: the body turned left to %.0f deg" % s["truth"]["rpy"][2])
check(worst < 6, "yaw: error stayed below 6 deg while turning (worst %.2f)" % worst)
worst = turn((0, -R, 0), 1.0)               # nose up
s = state()
check(s["truth"]["rpy"][1] > 30, "pitch: nose up to %.0f deg" % s["truth"]["rpy"][1])
check(worst < 6, "pitch: error stayed below 6 deg (worst %.2f)" % worst)
worst = turn((R, 0, 0), 1.0)                # roll right
s = state()
check(s["truth"]["rpy"][0] > 30, "roll: right wing down to %.0f deg" % s["truth"]["rpy"][0])
check(worst < 6, "roll: error stayed below 6 deg (worst %.2f)" % worst)
worst = turn((3 * R, -2 * R, 3 * R), 2.0)   # fast, all axes at once
check(worst < 10, "fast tumbling at 180 deg/s: error stayed below 10 deg (worst %.2f)" % worst)
s = settle(3.0)
check(max(abs(v) for v in s["truth"]["rate_dps"]) < 1, "the body stops when the keys are released")
check(s["error_deg"] < 4, "error after the motion: %.2f deg" % s["error_deg"])

print("== convergence")
do("perturb")
e0 = 0.0
for _ in range(20):                         # the filter starts correcting at once: catch the peak
    e0 = max(e0, state()["error_deg"]); time.sleep(0.02)
check(e0 > 20, "estimate knocked off: error %.1f deg" % e0)
s = settle(10.0)
check(s["error_deg"] < 5, "the filter converged again within 10 s: %.2f deg" % s["error_deg"])

print("== losing one IMU")
do("toggle_b"); s = settle(2.5)
check(not s["imu_b"]["running"] and s["estimate"]["gyro_source"] == 1, "imu_b stopped: the filter switched to the gyro of imu_a")
worst = turn((0, 0, -R), 1.5); s = settle(8.0)
check(s["error_deg"] < 5, "on imu_a alone: error %.2f deg after a turn" % s["error_deg"])
do("toggle_b"); s = settle(2.0)
check(s["imu_b"]["running"] and s["estimate"]["gyro_source"] == 2, "imu_b started again: back on its gyro")
do("toggle_a"); s = settle(1.5)
u0 = s["estimate"]["updates"]
worst = turn((0, -R, 0), 1.0); s = settle(3.0)
check(not s["imu_a"]["running"] and s["estimate"]["updates"] > u0, "imu_a stopped: the filter keeps running on imu_b")
check(s["error_deg"] < 6, "on imu_b alone (no heading reference): error %.2f deg after a turn" % s["error_deg"])
do("toggle_a"); settle(1.0)

print("== operations")
do("level"); s = settle(4.0)
check(max(abs(v) for v in s["truth"]["rpy"]) < 0.5, "level: the body is back to level, facing north")
check(s["error_deg"] < 4, "error after levelling: %.2f deg" % s["error_deg"])
get("/do?a=gains&kp=2.5&ki=0.1"); s = settle(0.5)
check(abs(s["gains"]["kp"] - 2.5) < 1e-9 and abs(s["gains"]["ki"] - 0.1) < 1e-9, "filter gains changed from the page")
do("reset"); time.sleep(0.2)
check(state()["estimate"]["updates"] < 1000, "reset: the filter started over")

try:
    errors = [l for l in open(work + "/orocos.log") if "ERROR" in l or "CRITICAL" in l or "FATAL" in l]
except IOError:
    errors = ["no orocos.log"]
check(not errors, "no errors in the Orocos log" + ("" if not errors else ": " + errors[0].strip()[:120]))

print("SUMMARY %d passed, %d failed" % (passed, failed))
sys.exit(failed)
PY
rc=$?
if ! kill -0 $pid 2>/dev/null; then echo "FAIL  the application died during the test"; rc=$((rc + 1)); fi
echo "logs: $work"
exit $rc
