#!/bin/bash
# Headless test of the IMU / AHRS application: starts it, drives the body
# through the same HTTP interface the web page uses and checks the result.
#
#   test.sh [port]           default port: 8766
#   test.sh [port] corba     the same checks on the two-process deployment
#                            over CORBA (run_corba.sh instead of run.sh)
#
# Needs the toolchain environment, like run.sh, plus python3. Prints one line
# per check and a SUMMARY line; the exit code is the number of failed checks.

here=$(cd "$(dirname "$0")" && pwd)
port=${1:-8766}
launcher=run.sh
[ "$2" = corba ] && launcher=run_corba.sh
work=$(mktemp -d)
( cd "$work" && exec "$here/$launcher" "$port" > "$work/app.log" 2>&1 ) &
pid=$!
# INT stops a deployer; a shell script started in the background ignores INT, so
# run_corba.sh gets TERM, on which it stops its processes
trap 'kill -INT $pid 2>/dev/null; sleep 1; kill -TERM $pid 2>/dev/null; wait $pid 2>/dev/null' EXIT

python3 - "$port" "$work" "$launcher" <<'PY'
import glob, json, os, sys, time, urllib.request

port, work, corba = sys.argv[1], sys.argv[2], sys.argv[3] == "run_corba.sh"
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

FILTERS = (("Mahony", "estimate"), ("Madgwick", "madgwick"))
table = []                                  # the comparison: (situation, Mahony, Madgwick)

def errors_of(s):
    return [s[key]["error_deg"] for _, key in FILTERS]

def both(values, limit, what, unit="deg"):
    """One check per filter, and a row in the comparison."""
    table.append((what, values[0], values[1], unit))
    for (name, _), v in zip(FILTERS, values):
        check(v < limit, "%s, %s: %.2f %s (limit %g)" % (what, name, v, unit, limit))

def turn(rate, seconds):
    """Hold a body rate [rad/s], like a held key; return the largest error seen of each filter [deg]."""
    worst, end = [0.0, 0.0], time.time() + seconds
    while time.time() < end:
        worst = [max(a, b) for a, b in zip(worst, errors_of(state(rate)))]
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

if corba:
    print("== two processes over CORBA")
    def pid_of(name):
        for line in open(work + "/app.log"):
            if "processes:" in line: return int(line.split(name)[1].split()[0].rstrip(",;"))
    sensors, fusion = pid_of("imu_sensors"), pid_of("imu_fusion")
    check(sensors and fusion and sensors != fusion and os.path.exists("/proc/%d" % sensors) and os.path.exists("/proc/%d" % fusion),
          "sensors and filters run in two processes (pids %s and %s)" % (sensors, fusion))

print("== page")
check("IMU / AHRS test application" in get("/"), "the page is served")

print("== rates and scheduler")
s = settle(2.5)                            # timing is published once per second
t = s["timing"]
check(abs(t["imu_a"]["hz"] - 200) < 4, "imu_a runs at 200 Hz (measured %.1f)" % t["imu_a"]["hz"])
check(abs(t["imu_b"]["hz"] - 800) < 16, "imu_b runs at 800 Hz (measured %.1f)" % t["imu_b"]["hz"])
check(abs(t["body"]["hz"] - 1000) < 20, "body runs at 1 kHz (measured %.1f)" % t["body"]["hz"])
check(abs(t["mag"]["hz"] - 50) < 1, "mag runs at 50 Hz (measured %.1f)" % t["mag"]["hz"])
check(abs(t["ahrs"]["hz"] - 800) < 16, "ahrs (Mahony) runs at the rate of the fastest IMU, 800 Hz (measured %.1f)" % t["ahrs"]["hz"])
check(abs(t["madgwick"]["hz"] - 800) < 16, "madgwick runs at the rate of the fastest IMU, 800 Hz (measured %.1f)" % t["madgwick"]["hz"])
realtime = all(t[k]["scheduler"] > 0 for k in ("body", "imu_a", "imu_b", "mag", "ahrs", "madgwick"))
print("INFO  scheduler: %s; worst jitter imu_a %.0f us, imu_b %.0f us" % (
    "real-time (SCHED_FIFO)" if realtime else "normal (no permission for real-time)",
    t["imu_a"]["jitter_us"], t["imu_b"]["jitter_us"]), flush=True)
check(10 < s["mag"]["age_ms"] < 45, "magnetometer readings arrive late (%.0f ms old)" % s["mag"]["age_ms"])
check(s["use_timestamps"], "the filters use the time stamps of the samples")
check(s["estimate"]["gyro_source"] == 2 and s["madgwick"]["gyro_source"] == 2, "both filters integrate the gyro of imu_b")

print("== at rest")
both(errors_of(s), 3, "level and still")

print("== rotating the body")
R = 1.0472                                  # 60 deg/s
worst = turn((0, 0, R), 2.0)                # yaw left
s = state()
check(60 < s["truth"]["rpy"][2] < 150, "yaw: the body turned left to %.0f deg" % s["truth"]["rpy"][2])
both(worst, 6, "worst while turning in yaw")
worst = turn((0, -R, 0), 1.0)               # nose up
s = state()
check(s["truth"]["rpy"][1] > 30, "pitch: nose up to %.0f deg" % s["truth"]["rpy"][1])
both(worst, 6, "worst while turning in pitch")
worst = turn((R, 0, 0), 1.0)                # roll right
s = state()
check(s["truth"]["rpy"][0] > 30, "roll: right wing down to %.0f deg" % s["truth"]["rpy"][0])
both(worst, 6, "worst while turning in roll")
worst = turn((3 * R, -2 * R, 3 * R), 2.0)   # fast, all axes at once
both(worst, 10, "worst while tumbling at 180 deg/s")
s = settle(3.0)
check(max(abs(v) for v in s["truth"]["rate_dps"]) < 1, "the body stops when the keys are released")
both(errors_of(s), 4, "3 s after the motion")

print("== convergence")
do("perturb")
peak, back, start = [0.0, 0.0], [None, None], time.time()
while time.time() - start < 12.0:           # how long until each filter is back below 3 deg
    e = errors_of(state())
    for i in range(2):
        peak[i] = max(peak[i], e[i])
        if peak[i] > 20 and e[i] < 3 and back[i] is None: back[i] = time.time() - start
    time.sleep(0.02)
check(min(peak) > 20, "both estimates knocked off: errors %.1f and %.1f deg" % tuple(peak))
both([b if b is not None else 99 for b in back], 12, "time to come back below 3 deg from 40 deg off", "s")
both(errors_of(state()), 4, "12 s after being knocked off")

print("== losing one IMU")
do("toggle_b"); s = settle(2.5)
check(not s["imu_b"]["running"] and s["estimate"]["gyro_source"] == 1 and s["madgwick"]["gyro_source"] == 1,
      "imu_b stopped: both filters switched to the gyro of imu_a")
t = s["timing"]
check(abs(t["ahrs"]["hz"] - 200) < 6 and abs(t["madgwick"]["hz"] - 200) < 6,
      "the filters then run at the rate of imu_a, 200 Hz (measured %.1f and %.1f)" % (t["ahrs"]["hz"], t["madgwick"]["hz"]))
turn((0, 0, -R), 1.5); s = settle(8.0)
both(errors_of(s), 6, "on imu_a alone, 8 s after a turn")
do("toggle_b"); s = settle(2.0)
check(s["imu_b"]["running"] and s["estimate"]["gyro_source"] == 2 and s["madgwick"]["gyro_source"] == 2,
      "imu_b started again: back on its gyro")
do("toggle_a"); s = settle(1.5)
u0 = [s[key]["updates"] for _, key in FILTERS]
turn((0, -R, 0), 1.0); s = settle(3.0)
check(not s["imu_a"]["running"] and all(s[key]["updates"] > u for (_, key), u in zip(FILTERS, u0)),
      "imu_a stopped: both filters keep running on imu_b")
both(errors_of(s), 6, "on imu_b alone, 3 s after a turn")
do("toggle_a"); settle(1.0)

print("== losing the magnetometer")
do("toggle_mag"); s = settle(1.5)
u0 = [s[key]["updates"] for _, key in FILTERS]
turn((0, 0, R), 1.0); s = settle(2.0)
check(not s["mag"]["running"] and all(s[key]["updates"] > u for (_, key), u in zip(FILTERS, u0)),
      "mag stopped: both filters keep running without a heading reference")
both(errors_of(s), 6, "without the magnetometer, 2 s after a turn")
do("toggle_mag"); s = settle(1.0)
check(s["mag"]["running"], "mag started again")

print("== time stamps")
def mean_while_turning(use):
    """Mean error of each filter in a steady turn at 180 deg/s."""
    do("timestamps&on=%d" % use)
    settle(1.5)                             # a held key overrides levelling: let the last command expire
    do("level"); settle(4.0)
    total, n, start = [0.0, 0.0], 0, time.time()
    while time.time() - start < 5.0:
        e = errors_of(state((0, 0, 3 * R)))
        if time.time() - start > 2.0:
            total = [a + b for a, b in zip(total, e)]; n += 1
        time.sleep(0.02)
    return [v / n for v in total]
used = mean_while_turning(1)
ignored = mean_while_turning(0)
check(not state()["use_timestamps"], "time stamps switched off from the page")
do("timestamps&on=1"); settle(1.5)
both(used, 2.5, "mean in a turn at 180 deg/s, time stamps used")
table.append(("mean in a turn at 180 deg/s, time stamps ignored", ignored[0], ignored[1], "deg"))
for (name, _), a, b in zip(FILTERS, used, ignored):
    check(b > a + 1.5, "%s: ignoring the age of the readings costs %.2f deg in that turn" % (name, b - a))

print("== operations")
do("level"); s = settle(4.0)
check(max(abs(v) for v in s["truth"]["rpy"]) < 0.5, "level: the body is back to level, facing north")
both(errors_of(s), 4, "after levelling")
t = state()["timing"]
table.append(("computing time per update", t["ahrs"]["exec_us"], t["madgwick"]["exec_us"], "us"))
get("/do?a=gains&kp=2.5&ki=0.1&beta=0.2&zeta=0.02"); s = settle(0.5)
g = s["gains"]
check(abs(g["kp"] - 2.5) < 1e-9 and abs(g["ki"] - 0.1) < 1e-9, "Mahony gains changed from the page")
check(abs(g["beta"] - 0.2) < 1e-9 and abs(g["zeta"] - 0.02) < 1e-9, "Madgwick gains changed from the page")
do("reset"); time.sleep(0.2)
s = state()
check(s["estimate"]["updates"] < 1000 and s["madgwick"]["updates"] < 1000, "reset: both filters started over")

print("== comparison")
print("INFO  %-52s %10s %10s" % ("", "Mahony", "Madgwick"))
for what, a, b, unit in table:
    print("INFO  %-52s %10.2f %10.2f  %s" % (what, a, b, unit))

logs = glob.glob(work + "/orocos.log") + glob.glob(work + "/*/orocos.log")
errors = [l for name in logs for l in open(name) if "ERROR" in l or "CRITICAL" in l or "FATAL" in l]
if len(logs) != (2 if corba else 1): errors.append("expected %d orocos.log, found %d" % (2 if corba else 1, len(logs)))
check(not errors, "no errors in the Orocos log%s" % ("s of both processes" if corba else "")
      + ("" if not errors else ": " + errors[0].strip()[:120]))

print("SUMMARY %d passed, %d failed" % (passed, failed))
sys.exit(failed)
PY
rc=$?
if ! kill -0 $pid 2>/dev/null; then echo "FAIL  the application died during the test"; rc=$((rc + 1)); fi
echo "logs: $work"
exit $rc
