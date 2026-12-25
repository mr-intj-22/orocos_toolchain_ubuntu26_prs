#!/bin/bash
# Run every migration test against an installed Orocos Toolchain.
#
#   migration_tests/run_all.sh <toolchain install prefix> [work dir]
#
# Requirements: the toolchain was built with CORBA (omniORB); cmake, a C++
# compiler, omniNames and the 'script' tool (util-linux, bsdextrautils) are
# installed. The script builds the test packages into <work dir>/prefix, starts
# its own naming service on port 2809 unless one is already listening, and
# prints one line per suite. Exit code: number of failed suites.
#
# The oroGen suites run only if the toolchain was built with -DBUILD_OROGEN=ON;
# they also need Ruby, castxml and the gems listed in the README.
#
# Optional: RTT_BUILD_DIR=<rtt build tree configured with -DENABLE_TESTS=ON>
# also runs RTT's own unit tests (about four minutes). In a top-level build:
#   cmake -DENABLE_TESTS=ON build/rtt && make -C build/rtt

set -u
here=$(cd "$(dirname "$0")" && pwd)
prefix=${1:?usage: run_all.sh <toolchain install prefix> [work dir]}
prefix=$(cd "$prefix" && pwd)
work=${2:-$(mktemp -d)}
mkdir -p "$work"
work=$(cd "$work" && pwd)
target=${OROCOS_TARGET:=gnulinux}
export OROCOS_TARGET

export PATH="$work/prefix/bin:$prefix/bin:$PATH"
export LD_LIBRARY_PATH="$prefix/lib:$prefix/lib/orocos/$target:$prefix/lib/orocos/$target/ocl${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export RTT_COMPONENT_PATH="$work/prefix/lib/orocos:$prefix/lib/orocos"
export CMAKE_PREFIX_PATH="$work/prefix:$prefix${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
export PKG_CONFIG_PATH="$work/prefix/lib/pkgconfig:$prefix/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
export LUA_PATH=";;$prefix/share/lua/5.1/?.lua"

failed=0
results=()
report() { # name status detail
  results+=("$(printf '%-28s %-5s %s' "$1" "$2" "$3")")
  [ "$2" = PASS ] || failed=$((failed + 1))
}
strip() { sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g; s/\r//g' "$@"; }

# Start a server process in a directory; its pid is left in $bg_pid. The
# subshell execs the program, so the pid is the program's own.
start_bg() { # dir logfile command...
  local dir=$1 log=$2; shift 2
  ( cd "$dir" && exec "$@" > "$log" 2>&1 < /dev/null ) &
  bg_pid=$!
}
stop_bg() { # pid
  kill -INT "$1" 2>/dev/null; sleep 1
  kill -KILL "$1" 2>/dev/null; wait "$1" 2>/dev/null
}

# ---------------------------------------------------------------- naming service
names_pid=
if ! (exec 3<>/dev/tcp/127.0.0.1/2809) 2>/dev/null; then
  mkdir -p "$work/omninames"
  # -start is only valid for a data directory that has not been used before
  if ls "$work/omninames"/omninames-* > /dev/null 2>&1; then names_start=(); else names_start=(-start 2809); fi
  omniNames "${names_start[@]}" -datadir "$work/omninames" -errlog "$work/omninames.log" \
    > /dev/null 2>&1 &
  names_pid=$!
  sleep 2
fi
if [ -z "${OMNIORB_CONFIG:-}" ]; then
  printf 'InitRef = NameService=corbaname::127.0.0.1:2809\n' > "$work/omniORB.cfg"
  export OMNIORB_CONFIG="$work/omniORB.cfg"
fi
trap '[ -n "$names_pid" ] && kill "$names_pid" 2>/dev/null' EXIT

# ---------------------------------------------------------------- build test packages
build_pkg() { # source dir
  local name; name=$(basename "$1")
  mkdir -p "$work/build/$name"
  ( cd "$work/build/$name" &&
    cmake "$1" -DCMAKE_INSTALL_PREFIX="$work/prefix" &&
    make -j"$(nproc)" install ) > "$work/build-$name.log" 2>&1
}
if build_pkg "$here/three_components" && build_pkg "$here/rt_logging"; then
  report "build test packages" PASS "UseOROCOS-RTT, orocos_component, orocos_executable"
else
  report "build test packages" FAIL "see $work/build-*.log"
  printf '%s\n' "${results[@]}"
  exit 1
fi

# ---------------------------------------------------------------- 1. three components over CORBA
"$here/three_components/run.sh" "$work/three" > "$work/three.out" 2>&1
rc=$?
report "three components (CORBA)" "$([ $rc -eq 0 ] && echo PASS || echo FAIL)" \
  "$(grep -E '^SUMMARY' "$work/three.out" | tail -1)"

# ---------------------------------------------------------------- 2. OCL tools from Lua
lua_suite() { # name script [args]
  local name=$1; shift
  mkdir -p "$work/$name"
  ( cd "$work/$name" && timeout 180 rttlua-$target "$@" < /dev/null ) > "$work/$name.out" 2>&1
  local sum; sum=$(grep -E '^SUMMARY' "$work/$name.out" | tail -1)
  # rttlua exits with 0 when a script aborts with an error, so require the summary
  if [ -n "$sum" ] && ! grep -q '^FAIL' "$work/$name.out" && [[ "$sum" == *" 0 failed" ]]; then
    report "$name" PASS "$sum"
  else
    report "$name" FAIL "${sum:-no summary; see $work/$name.out}"
  fi
}
lua_suite "OCL tools (Lua)" "$here/ocl_tools/ocl_test.lua"
lua_suite "XML deployment" "$here/ocl_tools/deploy_xml_test.lua" "$here/ocl_tools/pipeline.xml"

# ---------------------------------------------------------------- 3. interactive TaskBrowser
mkdir -p "$work/taskbrowser"
( cd "$work/taskbrowser" &&
  printf 'import("mig_test")\nloadComponent("processor","MigTest::Processor")\n' > tb.ops &&
  ( printf 'ls processor\nprocessor.scale(21)\ncd processor\ngain = 4.0\nscale(2.5)\nquit\n'; sleep 3 ) |
    timeout 60 script -qefc "deployer-$target -s tb.ops" /dev/null ) > "$work/taskbrowser.raw" 2>&1
strip "$work/taskbrowser.raw" > "$work/taskbrowser.out"
if grep -q 'Listing TaskContext processor' "$work/taskbrowser.out" &&
   grep -qE '^ = 42 *$' "$work/taskbrowser.out" && grep -qE '^ = 10 *$' "$work/taskbrowser.out"; then
  report "TaskBrowser (pty)" PASS "ls, operation call, cd, property assignment"
else
  report "TaskBrowser (pty)" FAIL "see $work/taskbrowser.out"
fi

# ---------------------------------------------------------------- 4. real-time logging
mkdir -p "$work/logging"
cp "$here/rt_logging/logging.cpf" "$work/logging/" && rm -f "$work/logging/rt.log"
start_bg "$work/logging" "$work/logging/deployer.log" deployer-$target -s "$here/rt_logging/logging.ops"
sleep 3
stop_bg $bg_pid
if grep -q '^INFO mig.test info: first message$' "$work/logging/rt.log" 2>/dev/null &&
   grep -q '^INFO mig.test info: second message$' "$work/logging/rt.log" &&
   ! grep -q 'debug: ' "$work/logging/rt.log"; then
  report "real-time logging" PASS "info logged to file, debug filtered by level"
else
  report "real-time logging" FAIL "see $work/logging"
fi

# ---------------------------------------------------------------- 5. package generator
mkdir -p "$work/gen" && rm -rf "$work/gen/gendemo" "$work/gen/build"
( cd "$work/gen" && orocreate-pkg gendemo component &&
  mkdir build && cd build && cmake ../gendemo -DCMAKE_INSTALL_PREFIX="$work/prefix" &&
  make -j"$(nproc)" install ) > "$work/gen.log" 2>&1
# Load it from another directory: import("gendemo") would otherwise pick up
# the source directory of the same name in the current directory.
mkdir -p "$work/gen/run"
printf 'require "rttlib"\nlocal d = rtt.getTC():getPeer("Deployer")\nlocal ok = d:import("gendemo") and d:loadComponent("g", "Gendemo")\nprint(ok and "GEN-OK" or "GEN-FAIL")\nos.exit(0)\n' > "$work/gen/run/load.lua"
if ( cd "$work/gen/run" && timeout 60 rttlua-$target load.lua < /dev/null 2>&1 ) | grep -q GEN-OK; then
  report "orocreate-pkg" PASS "generated package builds and its component loads"
else
  report "orocreate-pkg" FAIL "see $work/gen.log"
fi

# ---------------------------------------------------------------- 6. oroGen stack (if installed)
# Start a server process, run a Lua script in rttlua-corba against it.
corba_lua_suite() { # name script server-command...
  local name=$1 script=$2; shift 2
  mkdir -p "$work/$name"
  start_bg "$work/$name" "$work/$name/server.log" "$@"
  sleep 2
  # the trailing "--" makes rttlua-corba initialise its ORB
  ( cd "$work/$name" && timeout 180 rttlua-corba-$target "$script" -- < /dev/null ) > "$work/$name.out" 2>&1
  stop_bg $bg_pid
  local sum; sum=$(grep -E '^SUMMARY' "$work/$name.out" | tail -1)
  if [ -n "$sum" ] && ! grep -q '^FAIL' "$work/$name.out" && [[ "$sum" == *" 0 failed" ]]; then
    report "$name" PASS "$sum"
  else
    report "$name" FAIL "${sum:-no summary; see $work/$name.out}"
  fi
}

if [ -x "$prefix/bin/typegen" ]; then
  for d in "$prefix"/lib/ruby/* "$prefix"/lib/*/ruby/*; do
    [ -d "$d" ] && export RUBYLIB="$d${RUBYLIB:+:$RUBYLIB}"
  done
  export LD_LIBRARY_PATH="$LD_LIBRARY_PATH:$prefix/lib/typelib"

  # 6a. typekit generated by typegen from a C++ header
  if build_pkg "$here/typegen_types"; then
    corba_lua_suite "typegen typekit (CORBA)" "$here/typegen_types/typegen_test.lua" \
      deployer-corba-$target --DeployerName typegen_sink_deployer -s "$here/typegen_types/sink.ops"
  else
    report "typegen typekit (CORBA)" FAIL "build failed, see $work/build-typegen_types.log"
  fi

  # 6b. component project generated by oroGen, run in its generated deployment
  og="$work/orogen_project"
  mkdir -p "$og/tasks" &&
    cp "$here/orogen_project/mig_orogen.orogen" "$here/orogen_project/mig_orogen_types.hpp" "$og/" &&
    cp "$here/orogen_project/tasks/Task.hpp" "$here/orogen_project/tasks/Task.cpp" "$og/tasks/"
  if ( cd "$og" && orogen --corba --transports=corba,typelib mig_orogen.orogen &&
       mkdir -p build && cd build && cmake .. -DCMAKE_INSTALL_PREFIX="$work/prefix" &&
       make -j"$(nproc)" install ) > "$work/build-orogen_project.log" 2>&1; then
    corba_lua_suite "oroGen component (CORBA)" "$here/orogen_project/orogen_test.lua" \
      orogen_default_mig_orogen__Task
  else
    report "oroGen component (CORBA)" FAIL "generation or build failed, see $work/build-orogen_project.log"
  fi
else
  results+=("$(printf '%-28s %-5s %s' "oroGen stack" "SKIP" "typegen not installed (toolchain built without -DBUILD_OROGEN=ON)")")
fi

# ---------------------------------------------------------------- 7. RTT unit tests (optional)
if [ -n "${RTT_BUILD_DIR:-}" ] && [ -x "$RTT_BUILD_DIR/tests/corba-ipc-server" ]; then
  # two of the tests talk to these helper servers, which upstream expects to
  # be started by hand from the tests directory
  ( cd "$RTT_BUILD_DIR/tests" || exit 1
    ./corba-ipc-server > "$work/ipc-server.log" 2>&1 &
    s1=$!
    ./corba-mqueue-ipc-server > "$work/mq-ipc-server.log" 2>&1 &
    s2=$!
    sleep 3
    cd "$RTT_BUILD_DIR" && ctest --timeout 600 > "$work/rtt-ctest.log" 2>&1
    cp Testing/Temporary/LastTest.log "$work/rtt-LastTest.log" 2>/dev/null
    kill $s1 $s2 2>/dev/null
    wait $s1 $s2 2>/dev/null ) 2>/dev/null
  sum=$(grep -E 'tests passed' "$work/rtt-ctest.log")
  report "RTT unit tests" "$([[ "$sum" == 100%* ]] && echo PASS || echo FAIL)" "$sum"
fi

echo
printf '%s\n' "${results[@]}"
echo
echo "$failed suite(s) failed. Logs: $work"
exit $failed
