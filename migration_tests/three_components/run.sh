#!/bin/bash
# Start producer, processor and consumer in three deployer-corba processes and
# run the checker against them. Needs a running CORBA naming service
# (omniNames) and the toolchain environment (bin, lib and RTT_COMPONENT_PATH).
#
# Usage: run.sh [work-dir]        Exit code: number of failed checks.

here=$(cd "$(dirname "$0")" && pwd)
work=${1:-$(mktemp -d)}
mkdir -p "$work"
pids=()

cleanup() {
  for p in "${pids[@]}"; do kill -INT "$p" 2>/dev/null; done
  sleep 1
  for p in "${pids[@]}"; do kill -KILL "$p" 2>/dev/null; done
  wait 2>/dev/null
}
trap cleanup EXIT

for n in producer processor consumer; do
  mkdir -p "$work/$n"
  ( cd "$work/$n" && exec deployer-corba-${OROCOS_TARGET:-gnulinux} \
      --DeployerName "${n}_deployer" -s "$here/deploy/$n.ops" \
      > "$work/$n.log" 2>&1 < /dev/null ) &
  pids+=($!)
done

cd "$work" && timeout 180 mig_test_checker-${OROCOS_TARGET:-gnulinux} > "$work/checker.log" 2>&1
rc=$?

# Every server process must still be alive: a crash is a failure too.
for i in 0 1 2; do
  if ! kill -0 "${pids[$i]}" 2>/dev/null; then
    echo "FAIL  server process $i died during the test" >> "$work/checker.log"
    rc=$((rc + 1))
  fi
done

grep -E '^(==|PASS|FAIL|SUMMARY|SHUTDOWN)' "$work/checker.log"
echo "checker exit code: $rc   (logs in $work)"
exit $rc
